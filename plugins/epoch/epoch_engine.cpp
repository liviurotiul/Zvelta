// Epoch engine implementation.
#include "epoch_engine.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace epoch {

using synth::clampf;
using synth::dbToGain;

namespace {
constexpr float kInv2Pi = 0.15915494309f;
constexpr int kWanderSlots = 12;
constexpr float kHallSide = 1.1f;     // ERA = MODERN: gain of the hall's side signal
constexpr float kEchoMaxSec = 2.6f;   // echo line length (s); longer synced times halve (see renderChunk)
constexpr float kHandOver = 0.004f;   // crossfade (s) from the old to the new voice when a sounding note starts again
inline float sq(float x) { return x * x; }
inline uint32_t phaseSeed(const Patch& p, int hit) { return 0x5EED1u + 7919u * (uint32_t)p.hitSeed(hit); }
// filter damping Hz -> 0..1 knob of the reverb
inline float revDampKnob(float hz) { return clampf(std::log2(16000.0f / hz) / std::log2(16000.0f / 1500.0f), 0.0f, 1.0f); }
inline float echoDampKnob(float hz) { return clampf(1.0f - std::log(clampf(hz, 1200.0f, 16000.0f) / 1200.0f) / std::log(16000.0f / 1200.0f), 0.0f, 1.0f); }
// formant table: U, O, A, EE (F1, F2, F3)
const float kVowel[4][3] = {{300, 870, 2240}, {570, 840, 2410}, {730, 1090, 2440}, {270, 2290, 3010}};
const float kFmtGain[3] = {1.0f, 0.631f, 0.355f};   // 0 / -4 / -9 dB
const float kFmtQ[3] = {5, 7, 9};   // voice-like bandwidths: clear vowels on chords too
} // namespace

// ======================================================================== StereoSupersaw
void StereoSupersaw::set(float detuneKnob, float mixKnob, float spread) {
    detune_ = synth::Supersaw::detuneCurve(clampf(detuneKnob, 0.0f, 1.0f));
    const float x = clampf(mixKnob, 0.0f, 1.0f);
    const float centre = -0.55366f * x + 0.99785f;
    const float side = -0.73764f * x * x + 1.2841f * x + 0.044372f;
    const float norm = 1.0f / std::sqrt(centre * centre + 6.0f * side * side);
    int sideIdx = 0;
    for (int i = 0; i < 7; ++i) {
        if (i == 3) { gl_[i] = gr_[i] = centre * norm; continue; }
        const bool left = (sideIdx++ & 1) == 0;   // sides alternate L / R across the spread
        const float g = side * norm;
        gl_[i] = left ? g : g * (1.0f - spread);
        gr_[i] = left ? g * (1.0f - spread) : g;
    }
}

// ======================================================================== Voice
void Voice::updateEnvelopes(const VoiceCtx& c) {
    const Patch& p = *c.p;
    const float mw = c.mw;
    const float A = clampf(p.aA * c.atkMul + c.atkAdd, 0.001f, 20.0f);
    float D = p.aD, R = clampf(p.aR * c.relMul + c.relAdd, 0.005f, 30.0f);
    float fD = p.fD;
    if (p.aS <= 0.001f) { D = clampf(D * c.relMul + c.relAdd, 0.01f, 30.0f); fD = fD * c.relMul; }
    D *= 1.0f + (p.mwDecMul - 1.0f) * mw;
    R *= 1.0f + (p.mwRelMul - 1.0f) * mw;
    const float S = clampf(p.aS + p.mwSustain * mw, 0.0f, 1.0f);
    atkSec = A;
    amp.setParams(A, D, S, R);
    fenv.setParams(clampf(p.fA * c.atkMul + 0.5f * c.atkAdd, 0.001f, 20.0f), clampf(fD, 0.005f, 30.0f), p.fS,
                   clampf(p.fR * c.relMul, 0.005f, 30.0f));
}

void Voice::start(const VoiceCtx& c, int n, float v, bool fresh, synth::Rng& rng, int hit) {
    const Patch& p = *c.p;
    fs_ = c.fs;
    note = n;
    vel = v;
    active = true;
    gateOn = true;
    velGain = dbToGain(-p.velDb * std::pow(1.0f - clampf(v, 0.0f, 1.0f), 1.3f));
    pitchTarget = (float)n;
    pitch = (float)n;
    scoop0 = (p.scoopSt + p.mwScoop * c.mw) * (1.0f - p.velScoop * (1.0f - v));
    tSamples = 0;
    riserP = 0;
    riserPos = 0; swPos = 0;
    detDn = c.soloOscA ? 1.0f : synth::centsToRatio(-p.a.detune);
    detUp = c.soloOscA ? 1.0f : synth::centsToRatio(p.a.detune);
    riserLenMul = 1;
    if (fresh) {
        // strike() patches: one of a few chosen sets of phases. With random ones two layers on the same octave (saw and
        // SUB, the two saws of a pair) added or cancelled by chance, and identical hits differed by up to 8 LU; with a
        // single set fast repeats were copies of each other.
        synth::Rng fixed(phaseSeed(p, hit));
        synth::Rng& ph = p.strike() ? fixed : rng;
        a1.setWave(p.a.type == Osc::Pulse ? synth::Wave::Pulse : synth::Wave::Saw);
        a2.setWave(synth::Wave::Saw);
        b1.setWave(p.b.type == Osc::Pulse ? synth::Wave::Pulse : synth::Wave::Saw);
        wtA.setBank(c.banks[p.a.wt]); wtB.setBank(c.banks[p.b.wt]);
        setPhases(p, ph);
        a1.setPulseWidth(p.a.pw); b1.setPulseWidth(p.b.pw);
        const float det = c.soloOscA ? 0.0f : p.a.detune;
        ssMono.setDetune(det); ssMono.setMix(p.a.mix);
        ssSt.set(det, p.a.mix, p.a.spread);
        for (int k = 0; k < 8; ++k) shepPh[k] = ph.uniform();
        shepPhase = 0;
        for (auto& h : hpF0) h.reset();
        // fresh objects: synth::Noise / AnalogDrift / Lfo keep filter state across seed(), which made a
        // note depend on whatever the voice slot played before (renders were not repeatable)
        noise = synth::Noise();
        drift = synth::AnalogDrift();
        lfo = synth::Lfo();
        vib = synth::Lfo();
        const uint32_t ns = rng.nextU32() | 1u;
        noise.seed(ns);
        noiseR = synth::Noise();
        noiseR.seed((ns * 2654435761u) | 1u);
        for (synth::Svf* nf : {&nFilt, &nFiltR}) {
            nf->setSampleRate(c.fs);
            if (p.noiseBp > 0) { nf->setMode(synth::Svf::BP); nf->setQ(p.noiseQ); nf->setCutoff(p.noiseBp); }
            else if (p.noiseLp > 0) { nf->setMode(synth::Svf::LP); nf->setQ(0.707f); nf->setCutoff(p.noiseLp); }
            nf->reset();
        }
        for (int ch = 0; ch < 2; ++ch) {
            lad[ch].setSampleRate(c.fs); lad[ch].reset();
            lad[ch].setMode(p.filt == Filt::Lad12 ? synth::LadderFilter::LP12 : synth::LadderFilter::LP24);
            lad[ch].setFeedbackK(4.0f * p.reso); lad[ch].setBassComp(0.5f); lad[ch].setDrive(0.6f);
            svf[ch].setSampleRate(c.fs); svf[ch].reset();
            svf[ch].setMode(p.filt == Filt::SvfBp ? synth::Svf::BP : synth::Svf::LP);
            svf[ch].setQ(p.filt == Filt::SvfBp ? p.q : 0.707f * (1.0f + 6.0f * p.reso));
            hp1[ch].reset();
            if (p.hp1 > 0) hp1[ch].setCutoff(p.hp1, c.fs);
        }
        for (int ch = 0; ch < 2; ++ch) {
            fmt[ch].prepare(c.fs, kFmtQ, kFmtGain);
            if (ch == 0) drv2.reset();
        }
        amp.setSampleRate(c.fs); amp.setCurves(0.2f, 0.001f); amp.reset();
        fenv.setSampleRate(c.fs); fenv.setCurves(0.2f, 0.001f); fenv.reset();
        lfo.setSampleRate(c.fs); lfo.setShape((synth::Lfo::Shape)p.lfoShape); lfo.setRateHz(p.lfoRate);
        lfo.setFadeIn(p.lfoDelay); lfo.seed(rng.nextU32() | 1u); lfo.retrigger(ph.uniform());
        vib.setSampleRate(c.fs); vib.setShape(synth::Lfo::Sine); vib.setRateHz(p.vibRate);
        vib.setFadeIn(p.vibDelay); vib.retrigger(ph.uniform());
        drift.setSampleRate(c.fs); drift.setAmount(2.0f); drift.setRate(0.2f); drift.seed(0x1000u + (uint32_t)slot * 7919u);
        {
            synth::Rng sr(0xABCD00u + (uint32_t)slot * 104729u);
            driftStatic = 2.0f * sr.bipolar();          // +-2 cents per voice slot
            cutStatic = 0.26f * sr.bipolar();           // +-1.5 % cutoff
        }
        pwmPh = ph.uniform(); growlPh = 0; tremPh = 0; tremDiv = 0; tremPending = 0;
        swStage = 0; swLevel = 0;
        first = true;
        gainPrev = 0;
        inGain = 1;
        pan = p.panSpread * ((slot & 1) ? 1.0f : -1.0f) * (0.6f + 0.2f * (float)((slot >> 1) % 3));
    }
    updateEnvelopes(c);
    amp.noteOn(fresh);
    fenv.noteOn(fresh);
    if (p.riser == Riser::Swell) swStage = 1;
    nStage = 1;
    nEnv = p.noiseA <= 0.0005f ? 1.0f : 0.0f;
    nAtt = p.noiseA > 0.0005f ? 1.0f / (p.noiseA * c.fs) : 1.0f;
    nDec = std::exp(-6.9f / (std::max(p.noiseD, 0.001f) * c.fs));
}

void Voice::setPhases(const Patch& p, synth::Rng& ph) {
    a1.reset(ph.uniform()); a2.reset(ph.uniform()); b1.reset(ph.uniform());
    ssMono.reset(ph);
    ssSt.reset(ph);
    wtA.reset(ph.uniform());
    wtB.reset(ph.uniform());
    fmCar.reset(0); fmMod.reset(0);
    sinA = p.a.type == Osc::Sine ? 0.0f : ph.uniform();
    sinB = ph.uniform();
    subPh = 0;
}

void Voice::goOn(const Patch& p, int hit) {
    inGain = 0;
    inStep = 1.0f / (kHandOver * fs_);
    if (!p.rephase) return;
    synth::Rng ph(phaseSeed(p, hit));
    setPhases(p, ph);
}

void Voice::legato(const VoiceCtx& c, int n) {
    note = n;
    pitchTarget = (float)n;
    gateOn = true;
    if (c.p->glide <= 0.0f) pitch = (float)n;
}

void Voice::release(const VoiceCtx&) {
    gateOn = false;
    amp.noteOff();
    fenv.noteOff();
    if (swStage == 1 || swStage == 2) swStage = 3;
}

void Voice::kill(float sec) {
    amp.kill(sec);
    if (swStage > 0 && swStage < 4) {
        swStage = 4;
        const float n = sec * fs_;
        killStep_ = swLevel / (n > 1 ? n : 1);
    }
    gateOn = false;
}

bool Voice::render(const VoiceCtx& c, float* L, float* R, int m) {
    const Patch& p = *c.p;
    const float fs = c.fs, invFs = 1.0f / fs;
    const float tSec = (float)(tSamples * invFs);
    const float mw = c.mw, mo = c.motion;
    const float invM = 1.0f / (float)m;
    const bool solo = c.soloOscA;
    const bool oscStereo = p.oscStereo(), stereo = p.stereo();

    // ---------------- control rate
    lfo.setRateHz(p.lfoRate * (1.0f + (p.mwLfoRate - 1.0f) * mw));
    const float l1 = solo ? 0.0f : lfo.tick(m);
    float vibDepth = p.vibC * std::fmin(mo, 1.5f) + p.mwVibC * mw;
    vib.setRateHz(p.vibC > 0 ? p.vibRate : p.mwVibRate);
    const float vv = solo ? 0.0f : vib.tick(m) * vibDepth;
    const float dr = (c.driftOff || solo) ? 0.0f : (drift.tick(m) + driftStatic) * mo * (p.driftC * 0.5f);
    if (pitch != pitchTarget) {
        if (p.glide > 0.0f) {
            const float coef = 1.0f - std::exp(-(float)m / (p.glide / 4.6f * fs));
            pitch += (pitchTarget - pitch) * coef;
            if (std::fabs(pitchTarget - pitch) < 1e-4f) pitch = pitchTarget;
        } else pitch = pitchTarget;
    }
    const float sc = (scoop0 != 0.0f && !solo) ? scoop0 * std::exp(-tSec / p.scoopT) : 0.0f;
    const float sag = (p.sagSt != 0.0f && !solo && tSec > atkSec) ? p.sagSt * std::fmin(1.0f, (tSec - atkSec) / p.sagT) : 0.0f;

    // riser progress
    const float lenSec = c.riserBars * riserLenMul * c.barQuarters * 60.0f / c.bpm;
    float rPitch = 0, rCut = 0, rAmp = 1, tremDepth = 0;
    if (p.riser == Riser::Rise || p.riser == Riser::Fall) {
        const float pt = (float)riserPos;
        float rp = pt + (c.riserManualP - pt) * c.riserManualW;
        rp = clampf(rp, 0.0f, 1.0f);
        riserP = rp;
        if (p.riser == Riser::Rise) {
            rPitch = p.riserPitch * rp * rp;
            rCut = p.riserCutSt * std::pow(rp, 1.5f);
            rAmp = p.riserAmp0 + (p.riserAmp1 - p.riserAmp0) * rp * rp;
            tremDepth = p.riserTrem * rp * std::fmin(1.5f, mo);
            const int want = rp < 0.25f ? 0 : (rp < 0.5f ? 1 : (rp < 0.75f ? 2 : 3));
            tremPending = want;
        } else {
            rPitch = p.riserPitch * std::sqrt(rp);
            rCut = p.riserCutSt * rp;
            rAmp = p.riserAmp0 + (p.riserAmp1 - p.riserAmp0) * rp;
        }
    }
    if (solo) { rPitch = 0; }
    float tremGain = 1.0f;
    if (tremDepth > 0.0f) {
        static const float beats[4] = {1.0f, 0.5f, 0.25f, 0.125f};
        tremPh += (c.bpm / 60.0f / beats[tremDiv]) * (float)m * invFs;
        if (tremPh >= 1.0f) { tremPh -= std::floor(tremPh); tremDiv = tremPending; }
        tremGain = 1.0f - tremDepth * (0.5f - 0.5f * std::cos(synth::kTwoPi * tremPh));
    }
    float growl = 0;
    if (p.mwGrowlSt > 0 && mw > 0.0f) {
        growlPh += p.mwGrowlRate * (float)m * invFs;
        growlPh -= std::floor(growlPh);
        const float tri = growlPh < 0.5f ? 4.0f * growlPh - 1.0f : 3.0f - 4.0f * growlPh;
        growl = tri * p.mwGrowlSt * mw;
    }

    const float pn = solo ? pitch + c.bendSt
                          : pitch + c.bendSt + sc + sag + rPitch + (dr + l1 * p.lfoPitchC * mo + vv) * 0.01f;
    const float fA = synth::fastMidiToHz(pn + p.a.semi + p.a.cents * 0.01f);
    // E4: OSC B can take the inverted LFO pitch (A and SUB keep +depth, so the A-B interval swings by 2x)
    const float bInv = (p.lfoPitchBInv && !solo) ? 2.0f * l1 * p.lfoPitchC * mo * 0.01f : 0.0f;
    const float fB = synth::fastMidiToHz(pn + p.b.semi + p.b.cents * 0.01f - bInv);
    const float nDtA = fA * invFs, nDtB = fB * invFs;
    const float fSub = fA * std::exp2(p.subOct);
    const float nDtS = fSub * invFs;
    float subG = solo ? 0.0f : c.subGain * std::fmin(1.0f, sq(fSub / 30.0f));
    if (fSub > 0.45f * fs) subG = 0;

    // filter envelope (advanced over the chunk; cutoff ramps toward the end value)
    float fe = 0;
    const bool useFenv = p.envSt != 0.0f || p.mwFenvSt != 0.0f;
    if (useFenv) for (int i = 0; i < m; ++i) fe = fenv.process();
    // swell level at chunk start (cutoff tracks it)
    const float envAmt = (p.envSt + p.mwFenvSt * mw) * (1.0f - p.velEnv * (1.0f - vel));
    float cutN = c.cutBaseNote + envAmt * fe + p.velSt * (vel - 0.8f) + p.kt * ((float)note - 60.0f) +
                 l1 * p.lfoCutSt * mo + p.mwCutSt * mw + cutStatic * mo + p.gateCutSt * c.gateCut + rCut + growl;
    if (p.filt == Filt::SvfBp) cutN += 0.5f * c.toneSt;
    else if (p.filt != Filt::Formant) cutN += c.toneSt;
    if (p.riser == Riser::Swell) cutN += p.riserCutSt * swLevel;
    // MOTION above the middle (ERA = MODERN): a slow wander of its own in every voice, also on patches with a small LFO
    float wander = 0;
    if (c.life > 0.0f && !solo) {
        wander = c.life * synth::fastSin2Pi(0.11f * tSec + 0.37f * (float)(slot % kWanderSlots));
        cutN += 7.0f * wander;
    }
    float fc = clampf(synth::fastMidiToHz(cutN), 20.0f, 0.45f * fs);
    if (first) cutHz = fc;
    const float cutStep = (fc - cutHz) * invM;
    const bool cutMoving = std::fabs(cutStep) > 1e-4f || first;

    // mod wheel resonance (ladder patches with mwReso)
    if (p.mwReso != 0.0f && (p.filt == Filt::Lad24 || p.filt == Filt::Lad12) && !solo) {
        const float k = 4.0f * clampf(p.reso + p.mwReso * mw, 0.0f, 0.95f);
        lad[0].setFeedbackK(k); lad[1].setFeedbackK(k);
    }
    if (p.filt == Filt::Formant) {
        float pos = clampf(p.vowel + l1 * p.lfoVowel * mo + p.mwVowel * mw, 0.0f, 1.0f) * 3.0f;
        int i0 = (int)pos; if (i0 > 2) i0 = 2;
        const float fr = pos - (float)i0;
        const float oct = ((float)note - 60.0f) / 12.0f;
        float key = 1.0f + 0.08f * std::fmax(0.0f, oct);
        key = clampf(key, 0.75f, 1.25f);
        // E3: formant shift (default 1 = unchanged, the key clamp above is applied first)
        const float shift = clampf(key * p.fmtShift, 0.6f, 1.6f) * std::exp2((c.toneSt * 0.25f + p.mwCutSt * mw) / 12.0f);
        for (int k = 0; k < 3; ++k) {
            const float f = std::exp(std::log(kVowel[i0][k]) * (1.0f - fr) + std::log(kVowel[i0 + 1][k]) * fr) * shift;
            // two singers, not one: the right side is 3 % larger than the left
            fmt[0].setCutoff(k, clampf(stereo ? f * 1.015f : f, 60.0f, 0.45f * fs));
            if (stereo) fmt[1].setCutoff(k, clampf(f * 0.985f, 60.0f, 0.45f * fs));
        }
    }

    // FM index
    float fmI = 0;
    if (p.a.type == Osc::Fm && !solo) {
        const float ks = note > 72 ? std::fmax(0.35f, std::exp2(-((float)note - 72.0f) / 24.0f)) : 1.0f;
        const float velI = (0.35f + 0.65f * vel) * (1.0f / 0.8616f);   // play hard = brighter (1.0 at velocity 100)
        fmI = (p.a.fmI1 + (p.a.fmI0 - p.a.fmI1) * std::exp(-tSec / p.a.fmTau)) * c.fmMul * ks * velI + l1 * p.lfoFm * mo + p.mwFmI * mw;
        fmI = std::fmax(0.0f, fmI);
    }
    if (first) fmIPrev = fmI;
    const float fmStep = (fmI - fmIPrev) * invM;

    // PWM
    if (p.pwmRate > 0 && !solo) {
        pwmPh += p.pwmRate * (float)m * invFs;
        pwmPh -= std::floor(pwmPh);
        const float s = synth::fastSin2Pi(pwmPh) * p.pwmDepth * std::fmin(mo, 1.5f);
        a1.setPulseWidth(clampf(p.a.pw + s, 0.05f, 0.95f));
        b1.setPulseWidth(clampf(p.b.pw + s, 0.05f, 0.95f));
    }
    const float morphA = clampf(p.a.morph + p.lfoMorph * mo * (0.5f + 0.5f * l1) + p.mwMorph * mw, 0.0f, 1.0f);
    const float morphB = clampf(p.b.morph + p.mwMorph * mw, 0.0f, 1.0f);

    // Shepard partials
    float shepDt[8], shepG[8];
    if (p.a.type == Osc::Shepard) {
        shepPhase += p.shepDir * (float)m * invFs / lenSec * (1.0f + (p.mwSpeed - 1.0f) * mw);
        if (shepPhase >= 1.0f) {
            shepPhase -= 1.0f;
            for (int k = 7; k > 0; --k) shepPh[k] = shepPh[k - 1];
            shepPh[0] = 0.0f;
        } else if (shepPhase < 0.0f) {   // E2 falling: old partial k+1 becomes partial k at the same frequency
            shepPhase += 1.0f;
            for (int k = 0; k < 7; ++k) shepPh[k] = shepPh[k + 1];
            shepPh[7] = 0.0f;            // the new top partial enters at x = 8, where its gain is 0
        }
        const float fBase = synth::fastMidiToHz(pn) / 16.0f;
        for (int k = 0; k < 8; ++k) {
            const float x = (float)k + shepPhase;
            const float f = fBase * std::exp2(x);
            shepDt[k] = f * invFs;
            shepG[k] = f < 0.45f * fs ? (0.5f - 0.5f * std::cos(synth::kTwoPi * x / 8.0f)) * 0.4f : 0.0f;
        }
    }

    // amplitude / pan
    const float gA = solo ? 1.0f : dbToGain(p.a.db + p.mwOscADb * mw);
    const float body = p.toneBody != 0.0f ? p.toneBody * c.toneSt * (1.0f / 24.0f) : 0.0f;
    const float gB = (solo || p.b.type == Osc::None) ? 0.0f : dbToGain(p.b.db + body);
    const float gN = (solo || p.noise == 0) ? 0.0f : dbToGain(p.noiseDb + body);
    // white noise has the same power at every sample rate, so at 96 kHz half of it lies above the audible range (ERA =
    // MODERN makes up for it; pink noise does not need it)
    const float white = 0.6f * (c.modern && fs > 48000.0f ? std::sqrt(fs / 48000.0f) : 1.0f);
    const float nSide = 0.70710678f * p.noiseWide, nMid = std::sqrt(1.0f - nSide * nSide);
    float ampMod = velGain * rAmp * tremGain;
    if (p.lfoAmpDb != 0.0f && !solo) ampMod *= dbToGain(p.lfoAmpDb * std::fmin(mo, 2.0f) * l1);
    if (c.snap > 0.0f && !solo) {   // ATTACK below the middle (ERA = MODERN): the first 10 ms stand out, on a gate patch those of every step
        const float age = p.gate && !p.arp ? std::fmin(tSec, c.stepSec) : tSec;
        ampMod *= (1.0f + 1.8f * c.snap * std::exp(-age / 0.008f)) / (1.0f + 0.6f * c.snap);
    }
    float pn2 = clampf(pan + l1 * p.lfoPan * std::fmin(mo, 1.5f) + (p.panSpread > 0.0f ? 0.5f * wander : 0.0f), -1.0f, 1.0f);
    if (solo) pn2 = 0;
    const float pL = std::cos((pn2 + 1.0f) * 0.25f * synth::kPi) * 1.41421356f;
    const float pR = std::sin((pn2 + 1.0f) * 0.25f * synth::kPi) * 1.41421356f;
    const float gTarget = ampMod;
    if (first) gainPrev = gTarget;
    const float gStep = (gTarget - gainPrev) * invM;

    // voice drive
    const bool vdrive = p.voiceDriveDb > 0.0f && !solo;
    const float vg = c.voiceDrive, vn = c.voiceDriveNorm;

    // HP at f0 (supersaw pads)
    if (p.a.hpF0) { hpF0[0].setCutoff(fA, fs); hpF0[1].setCutoff(fA, fs); }

    if (first) { dtA = nDtA; dtB = nDtB; dtS = nDtS; }
    const float dAs = (nDtA - dtA) * invM, dBs = (nDtB - dtB) * invM, dSs = (nDtS - dtS) * invM;
    const synth::SineTable& st = synth::sineTable();
    const float ring = solo ? 0.0f : p.ring;
    const double swInc = 1.0 / (double)(lenSec * fs);
    const float swSus = clampf(p.aS + p.mwSustain * mw, 0.0f, 1.0f);
    const float swD = std::exp(-6.9f / (std::max(0.005f, p.aD * c.relMul + c.relAdd) * fs));
    const float swR = std::exp(-6.9f / (std::max(0.005f, p.aR * c.relMul + c.relAdd) * fs));

    for (int i = 0; i < m; ++i) {
        dtA += dAs; dtB += dBs; dtS += dSs;
        fmIPrev += fmStep;
        gainPrev += gStep;
        // ---- OSC A
        float al = 0, ar = 0;
        switch (p.a.type) {
        case Osc::Saw: case Osc::Pulse: al = a1.process(dtA); break;
        case Osc::Saw2: {
            const float s1 = a1.process(dtA * detDn), s2 = a2.process(dtA * detUp);
            if (oscStereo) { const float sp = p.a.spread; al = 0.5f * (s1 + s2 * (1.0f - sp)); ar = 0.5f * (s1 * (1.0f - sp) + s2); }
            else al = 0.5f * (s1 + s2);
            break;
        }
        case Osc::SS7:
            if (oscStereo) ssSt.process(dtA, al, ar); else al = ssMono.process(dtA);
            if (p.a.hpF0) { al = hpF0[0].hp(al); if (oscStereo) ar = hpF0[1].hp(ar); }
            break;
        case Osc::Wt: al = wtA.process(dtA, morphA); break;
        case Osc::Sine:
            al = synth::sinLut(st, sinA);
            sinA += dtA; if (sinA >= 1.0f) sinA -= 1.0f;
            break;
        case Osc::Fm: {
            const float mod = fmMod.process(st, dtA * p.a.fmRatio, 0.0f);
            al = fmCar.process(st, dtA, fmIPrev * mod * kInv2Pi);
            break;
        }
        case Osc::Shepard: {
            float s = 0;
            for (int k = 0; k < 8; ++k) {
                if (shepG[k] <= 0.0f) { shepPh[k] += shepDt[k]; shepPh[k] -= (float)(int)shepPh[k]; continue; }
                const float ph = shepPh[k];
                s += shepG[k] * (synth::sinLut(st, ph) + 0.3f * synth::sinLut(st, ph + ph));
                shepPh[k] = ph + shepDt[k];
                shepPh[k] -= (float)(int)shepPh[k];
            }
            al = s;
            break;
        }
        default: break;
        }
        if (!oscStereo) ar = al;
        // ---- OSC B (mono)
        float b = 0;
        if (gB > 0.0f) {
            switch (p.b.type) {
            case Osc::Saw: case Osc::Pulse: b = b1.process(dtB); break;
            case Osc::Wt: b = wtB.process(dtB, morphB); break;
            case Osc::Sine: b = synth::sinLut(st, sinB); sinB += dtB; if (sinB >= 1.0f) sinB -= 1.0f; break;
            default: break;
            }
        }
        float xl, xr;
        if (ring > 0.0f) {
            const float rb = b;
            xl = (1.0f - ring) * (al * gA + rb * gB) + ring * al * rb;
            xr = (1.0f - ring) * (ar * gA + rb * gB) + ring * ar * rb;
        } else {
            xl = al * gA + b * gB;
            xr = ar * gA + b * gB;
        }
        // ---- noise
        if (gN > 0.0f) {
            float nz = p.noise == 2 ? noise.pink() * 3.0f : noise.white() * white;
            const bool nf = p.noiseBp > 0 || p.noiseLp > 0;
            if (nf) nz = nFilt.process(nz);
            float nr = nz;
            if (nSide > 0.0f) {
                float n2 = p.noise == 2 ? noiseR.pink() * 3.0f : noiseR.white() * white;
                if (nf) n2 = nFiltR.process(n2);
                const float mid = nMid * nz, sd = nSide * n2;
                nz = mid + sd; nr = mid - sd;
            }
            float ng = gN;
            if (p.noiseAD) {
                if (nStage == 1) { nEnv += nAtt; if (nEnv >= 1.0f) { nEnv = 1.0f; nStage = 2; } }
                else nEnv *= nDec;
                ng *= nEnv;
            }
            xl += nz * ng; xr += nr * ng;
        }
        if (vdrive) {
            if (c.modern && fs < 80000.0f) {   // at 2x: 15 dB less aliasing on high notes
                drv2.process(xl, xr, vg, vn);
            } else { xl = synth::fastTanh(vg * xl) * vn; xr = synth::fastTanh(vg * xr) * vn; }
        }
        // ---- filter
        float yl = xl, yr = xr;
        if (cutMoving) cutHz += cutStep;
        switch (solo ? Filt::Off : p.filt) {
        case Filt::Lad24: case Filt::Lad12:
            if (cutMoving) { lad[0].setCutoffFast(cutHz); if (stereo) lad[1].setCutoffFast(cutHz); }
            yl = lad[0].process(xl);
            yr = stereo ? lad[1].process(xr) : yl;
            break;
        case Filt::SvfLp: case Filt::SvfBp:
            if (cutMoving) { svf[0].setCutoffFast(cutHz); if (stereo) svf[1].setCutoffFast(cutHz); }
            yl = svf[0].process(xl) * (p.filt == Filt::SvfBp ? 1.6f : 1.0f);
            yr = stereo ? svf[1].process(xr) * (p.filt == Filt::SvfBp ? 1.6f : 1.0f) : yl;
            break;
        case Filt::Formant: {
            yl = yr = 2.0f * fmt[0].process(xl);
            if (stereo) yr = 2.0f * fmt[1].process(xr);
            break;
        }
        default: break;
        }
        if (p.hp1 > 0 && !solo) { yl = hp1[0].hp(yl); yr = stereo ? hp1[1].hp(yr) : yl; }
        // ---- sub (post filter, clean, centre-panned)
        float s = 0.0f;
        if (subG > 0.0f) {
            s = synth::sinLut(st, subPh) * subG;
            subPh += dtS; if (subPh >= 1.0f) subPh -= 1.0f;
        }
        // ---- VCA
        float env;
        if (p.riser == Riser::Swell && swStage > 0) {
            switch (swStage) {
            case 1: {
                swPos += swInc;
                if (swPos >= 1.0) { swPos = 1.0; swLevel = 1.0f; swStage = 2; }
                else { const float u = (float)swPos; swLevel = u * u * u; }
                break;
            }
            case 2: swLevel = swSus + (swLevel - swSus) * swD; break;
            case 3: swLevel *= swR; if (swLevel < 1e-5f) { swLevel = 0; swStage = 5; } break;
            case 4: swLevel -= killStep_; if (swLevel <= 0) { swLevel = 0; swStage = 5; } break;
            default: swLevel = 0; break;
            }
            env = swLevel;
        } else {
            env = amp.process();
        }
        float g = env * gainPrev;
        if (c.gateAmp) g *= c.gateAmp[i];
        if (inGain < 1.0f) { inGain = std::fmin(1.0f, inGain + inStep); g *= inGain; }
        L[i] += (yl * pL + s) * g;
        R[i] += (yr * pR + s) * g;
    }
    if (cutMoving) cutHz = fc;
    dtA = nDtA; dtB = nDtB; dtS = nDtS;
    fmIPrev = fmI;
    gainPrev = gTarget;
    first = false;
    tSamples += m;
    if (p.riser == Riser::Rise || p.riser == Riser::Fall) riserPos = std::fmin(1.0, riserPos + (double)m / ((double)lenSec * fs));

    // finished?
    if (p.riser == Riser::Swell) {
        if (swStage == 5) { active = false; return false; }
        return true;
    }
    if (!amp.isActive()) { active = false; return false; }
    if (amp.stage() == synth::Adsr::Sustain && amp.level() < 1e-5f) { active = false; return false; }
    return true;
}

// ======================================================================== Engine
Engine::Engine() {
    // wavetables (allocating: constructor only)
    bank_[WT_ORGAN].buildFromPartials(2, [](int fr, int h, float& a, float& ph) {
        ph = 0;
        a = 0;
        switch (h) {
        case 1: a = 1.0f; break;
        case 2: a = 0.6f; break;
        case 3: a = 0.3f; break;
        case 4: a = 0.35f; break;
        case 8: a = 0.15f; break;
        case 6: a = fr ? 0.25f : 0.0f; break;
        case 10: a = fr ? 0.12f : 0.0f; break;
        case 12: a = fr ? 0.10f : 0.0f; break;
        case 16: a = fr ? 0.08f : 0.0f; break;
        default: break;
        }
    });
    bank_[WT_HOLLOW].buildFromPartials(1, [](int, int h, float& a, float& ph) {
        ph = 0;
        a = (h & 1) ? 1.0f / std::pow((float)h, 1.5f) : 0.08f / (float)h;
        if (h > 64) a = 0;
    });
    bank_[WT_GLASS].buildFromPartials(1, [](int, int h, float& a, float& ph) {
        ph = 0;
        static const int n[6] = {1, 2, 4, 7, 11, 16};
        static const float g[6] = {1, .5f, .35f, .25f, .18f, .12f};
        a = 0;
        for (int k = 0; k < 6; ++k) if (h == n[k]) a = g[k];
    });
    bank_[WT_SOFTBRASS].buildFromPartials(1, [](int, int h, float& a, float& ph) {
        ph = 0;
        a = (1.0f / (float)h) * std::exp(-(float)h / 18.0f);
    });
    for (int i = 0; i < WT_COUNT; ++i) ctx_.banks[i] = &bank_[i];
    for (auto& s : mac_) s.snap(0.5f);
    prepare(48000.0);
}

const Patch& Engine::patchFor(int idx, bool modern) const { return testPatches ? testPatch(idx % TP_COUNT) : patch(idx, modern); }

void Engine::prepare(double fs) {
    fs_ = fs;
    const float f = (float)fs;
    scopeRate.store(f * 0.5f, std::memory_order_relaxed);
    ctx_.fs = f;
    heat_.prepare(f);
    ens_.prepare(f);
    ens_.setRates(0.62f, 5.9f);
    cloud_.prepare(f);
    echo_.prepare(f, kEchoMaxSec);
    echo_.setPingPong(true);
    echo_.setMix(1.0f);
    rev_.prepare(f);
    hall_.prepare(f);
    air_.prepare(f);
    wide_.prepare(f);
    wide_.setBassMono(0.0f);   // the mono-maker below does that
    lim_.prepare(f);
    dcL_.setSampleRate(f, 10.0f); dcR_.setSampleRate(f, 10.0f);
    tiltL_.setCutoff(1500.0f, f); tiltR_.setCutoff(1500.0f, f);
    for (int c = 0; c < 2; ++c) {
        growlBp_[c].setSampleRate(f); growlBp_[c].setMode(synth::Svf::BP); growlBp_[c].setQ(2.5f); growlBp_[c].setCutoff(700.0f);
    }
    monoHp_.setSampleRate(f); monoHp_.setMode(synth::Svf::HP); monoHp_.setQ(0.5f); monoHp_.setCutoff(160.0f);
    for (auto& s : mac_) s.setTime(0.015f, f);
    mw_.setTime(0.02f, f);
    bend_.setTime(0.005f, f);
    expr_.setTime(0.02f, f);
    fxInStep_ = 1.0f / (0.010f * f);
    duckA_ = 1.0f - std::exp(-1.0f / (0.010f * f));
    duckR_ = 1.0f - std::exp(-1.0f / (0.250f * f));
    reset();
}

void Engine::reset() {
    rng_.setSeed(0xE90C4u);
    arpRng_.setSeed(0x5EEDA7u);
    arpLast_ = -1;
    for (auto& k : keyDown_) k = false;
    arpN_ = 0; arpIdx_ = 0; arpPlaying_ = -1;
    pedal_ = false;
    arpLate_ = false;
    mwRaw_ = atRaw_ = bendRaw_ = breathRaw_ = 0;
    exprRaw_ = 1; exprSeen_ = false;
    mw_.snap(0); bend_.snap(0); expr_.snap(1);
    keyClock_ = 0;
    freePos_ = 0; lastStep_ = -1000000;
    gEnv_ = gSm_ = gCut_ = 0;
    riserW_ = riserMwP_ = 0;
    swState_ = 0; swGain_ = 1; swStep_ = 0;
    samplePos = 0;
    stepPos_ = -(1LL << 40);
    hit_ = -1; hitAt_ = 0;
    gateTrigCount = 0; arpCount = 0;
    idle_ = true; idleSamples_ = 0;
    snapMacros_ = true;
    for (auto& s : mac_) s.snap();
    peakHold_ = 0;
    outPeak.store(0, std::memory_order_relaxed);
    for (int i = 0; i < kScope; ++i) { scopeL[i].store(0, std::memory_order_relaxed); scopeR[i].store(0, std::memory_order_relaxed); }
    applyPatch(req_);
    publish(0);
}

// clears everything after the voices (the FX tails, filters and followers)
void Engine::resetFx() {
    heat_.reset(); air_.reset(); ens_.reset(); cloud_.reset(); echo_.reset(); rev_.reset(); hall_.reset(); wide_.reset();
    dcL_.reset(); dcR_.reset(); tiltL_.reset(); tiltR_.reset(); lim_.reset();
    growlBp_[0].reset(); growlBp_[1].reset(); monoHp_.reset();
    duckEnv_ = wetDuckEnv_ = 0;
    echoLive_ = revLive_ = false;
}

void Engine::applyPatch(const Setup& su) {
    const int idx = su.patch;
    cur_ = idx;
    modern_ = su.modern;
    ctx_.modern = modern_;
    p_ = &patchFor(idx, modern_);
    ctx_.p = p_;
    const Patch& p = *p_;
    for (auto& v : v_) { v.active = false; v.gateOn = false; v.amp.reset(); }
    alloc_.reset();
    alloc_.setMode(p.mono ? synth::VoiceAllocator<kVoices>::Mode::Legato : synth::VoiceAllocator<kVoices>::Mode::Poly);
    alloc_.setMaxVoices(p.mono ? 1 : kVoices);
    // arp patches latch their notes themselves: with the allocator's pedal down too, no arp note ever ended
    if (pedal_ && !p.arp) { synth::VoiceEvent tmp[kVoices]; alloc_.sustainPedal(true, tmp); }
    arpN_ = 0; arpIdx_ = 0; arpPlaying_ = -1;
    hit_ = -1;
    ctx_.cutBaseNote = synth::hzToMidi(p.cut);
    heat_.setVoicing(p.heatX, p.heatTone);
    heat_.reset();
    air_.reset();
    ens_.setDepth(0.6f + 0.4f * p.ens);
    ens_.setMix(0.5f * p.ens);
    ens_.reset();
    cloud_.setPitches(p.cloudPitch, p.cloudN);
    cloud_.reset();
    // echo_ / rev_ are not cleared here: echoLive_ / revLive_ = false below makes renderChunk clear them
    // right before first use (clearing here too doubled the large memsets of a patch switch)
    echo_.setDamping(echoDampKnob(p.echoLp));
    auto setRoom = [&](auto& v) {
        v.setSize(clampf((p.revSize - 0.7f) / 0.9f, 0.0f, 1.0f));
        v.setDamping(revDampKnob(p.revDamp));
        v.setPreDelay(p.revPre);
        v.setLowCut(p.revLow);
    };
    if (modern_) setRoom(hall_); else setRoom(rev_);
    lim_.reset();
    lim_.setCeiling(dbToGain(p.ceilDb));
    dcL_.reset(); dcR_.reset();
    tiltL_.reset(); tiltR_.reset();
    growlBp_[0].reset(); growlBp_[1].reset(); monoHp_.reset();
    wide_.reset();
    busTrim_ = dbToGain(p.trimDb);
    gSmCoef_ = 1.0f - std::exp(-1.0f / (std::fmax(p.gateAtk, 0.0002f) * (float)fs_));
    motionPh_ = 0; growlPh_ = 0;
    duckEnv_ = wetDuckEnv_ = 0; echoModPh_ = 0;
    prevAct_ = 0;
    revRtSet_ = -1; shimSet_ = -1; echoFbSet_ = -1;
    gEnv_ = gSm_ = gCut_ = 0;
    riserW_ = 0;
    arpLate_ = false;
    for (auto& s : mac_) s.snap();
    updateDerived(0);
    // snap the per-chunk FX values to their targets
    heatG_ = heatGT_; heatMk_ = heatMkT_; heatMix_ = heatMixT_;
    echoWet_ = echoWetT_; revWet_ = revWetT_; dry_ = dryT_; outGain_ = outGainT_; cloudAmt_ = cloudAmtT_;
    airAmt_ = airAmtT_; duck_ = duckT_;
    echoLive_ = revLive_ = false;
    patchShown.store(idx, std::memory_order_relaxed);
}

int Engine::freeFadeSlot() {
    int best = kVoices;
    float lv = 1e9f;
    for (int i = kVoices; i < kVoices + kFade; ++i) {
        if (!v_[i].active) return i;
        if (v_[i].level() < lv) { lv = v_[i].level(); best = i; }
    }
    return best;
}

void Engine::applyEvents(const synth::VoiceEvent* ev, int n) {
    for (int k = 0; k < n; ++k) {
        const synth::VoiceEvent& e = ev[k];
        Voice& v = v_[e.voice];
        switch (e.type) {
        case synth::VoiceEvent::Start: {
            bool fresh = !v.active;
            const bool goOn = v.active && p_->runOn && (p_->mono || e.note == v.note);
            // the old note fades in a spare slot: another note, or a sound that starts over from its beginning
            // (a repeated swell jumped to zero, a repeated hit kept the phases of the old one)
            if (goOn || (v.active && !p_->mono && (e.note != v.note || p_->riser != Riser::None || p_->strike()))) {
                const int f = freeFadeSlot();
                v_[f] = v;
                v_[f].slot = f;
                v_[f].kill(kHandOver);
                fresh = !goOn;
            }
            v.slot = e.voice;
            if (p_->strike() && (hit_ < 0 || (double)(samplePos - hitAt_) > 0.03 * fs_)) { ++hit_; hitAt_ = samplePos; }
            v.start(ctx_, e.note, e.velocity, fresh, rng_, std::max(hit_, 0));
            if (goOn) v.goOn(*p_, std::max(hit_, 0));
            if (modern_ && playing_ && p_->riser != Riser::None && p_->riser != Riser::Shepard) {
                // played live, a riser starts a little early or late: move its end to the nearest beat (at most 1/4 beat)
                const double len = (double)ctx_.riserBars * ctx_.barQuarters, end = ppqNow_ + len, d = std::floor(end + 0.5) - end;
                if (std::fabs(d) <= 0.25 && len >= 1.0) v.riserLenMul = (float)((len + d) / len);
            }
            break;
        }
        case synth::VoiceEvent::Legato: v.legato(ctx_, e.note); break;
        case synth::VoiceEvent::Release: v.release(ctx_); break;
        }
    }
}

void Engine::noteOnInternal(int note, float vel) {
    if (note < 0 || note > 127) return;
    keyDown_[note] = true;
    keyVel_[note] = vel;
    keyAge_[note] = ++keyClock_;
    idle_ = false;
    idleSamples_ = 0;
    if (swState_) return;   // replayed after the patch switch
    bool any = false;
    for (int i = 0; i < kVoices; ++i) any = any || (v_[i].active && v_[i].gateOn);
    if (p_->gate && !any) {
        if (!playing_) { freePos_ = 0; lastStep_ = -1000000; }
        else if (!p_->arp) { gEnv_ = 1.0f; gCut_ = 1.0f; }
    }
    if (p_->arp) {
        const bool wasEmpty = arpN_ == 0;
        bool have = false;
        for (int i = 0; i < arpN_; ++i) have = have || arpNotes_[i] == note;
        if (!have && arpN_ < 32) {
            int pos = arpN_;
            while (pos > 0 && arpNotes_[pos - 1] > note) { arpNotes_[pos] = arpNotes_[pos - 1]; --pos; }
            arpNotes_[pos] = note;
            ++arpN_;
        }
        arpVel_ = vel;
        if (wasEmpty) { arpIdx_ = 0; arpLate_ = playing_; if (!playing_) { freePos_ = 0; lastStep_ = -1000000; } }
        return;
    }
    synth::VoiceEvent out[kVoices];
    const int n = alloc_.noteOn(note, vel, out);
    applyEvents(out, n);
}

void Engine::noteOffInternal(int note) {
    if (note < 0 || note > 127) return;
    keyDown_[note] = false;
    if (swState_) return;
    if (p_->arp) {
        if (pedal_) return;   // pedal latches the arp
        int w = 0;
        for (int i = 0; i < arpN_; ++i) if (arpNotes_[i] != note) arpNotes_[w++] = arpNotes_[i];
        arpN_ = w;
        if (arpN_ == 0 && arpPlaying_ >= 0) {
            synth::VoiceEvent out[kVoices];
            applyEvents(out, alloc_.noteOff(arpPlaying_, out));
            arpPlaying_ = -1;
        }
        return;
    }
    synth::VoiceEvent out[kVoices];
    applyEvents(out, alloc_.noteOff(note, out));
}

void Engine::allSoundOff(bool hard) {
    synth::VoiceEvent out[kVoices];
    applyEvents(out, alloc_.allNotesOff(out));
    for (auto& k : keyDown_) k = false;
    arpN_ = 0; arpPlaying_ = -1; arpLate_ = false;
    // CC123 All Notes Off is a key-up for every note: the releases ring out (hosts send it on stop)
    if (!hard) return;
    for (auto& v : v_) if (v.active) v.kill(0.004f);
    // CC120 All Sound Off also silences the FX tails: the 8 ms switch fade, then applyPatch()
    // (same patch) resets every FX state; no key is down, so nothing is retriggered.
    if (swState_ == 0 && !idle_) { swState_ = 1; swStep_ = -1.0f / (0.008f * (float)fs_); }
}

void Engine::handleMidi(const MidiEvent& e) {
    switch (e.type()) {
    case 0x90:
        if (e.data2 > 0) noteOnInternal(e.data1, (float)e.data2 / 127.0f);
        else noteOffInternal(e.data1);
        break;
    case 0x80: noteOffInternal(e.data1); break;
    case 0xB0:
        if (e.data1 == 1) mwRaw_ = (float)e.data2 / 127.0f;
        else if (e.data1 == 2) breathRaw_ = (float)e.data2 / 127.0f;
        else if (e.data1 == 11) {
            // some hosts send a 0 for every controller before anything was played: expression starts to count with
            // the first value above 0
            exprSeen_ = exprSeen_ || e.data2 > 0;
            if (exprSeen_) exprRaw_ = (float)(e.data2 * e.data2) / (127.0f * 127.0f);
        }
        else if (e.data1 == 64) {
            const bool down = e.data2 >= 64;
            if (down == pedal_) break;
            pedal_ = down;
            if (swState_) break;
            if (p_->arp) {
                if (!down) {
                    int w = 0;
                    for (int i = 0; i < arpN_; ++i) if (keyDown_[arpNotes_[i]]) arpNotes_[w++] = arpNotes_[i];
                    arpN_ = w;
                    if (arpN_ == 0 && arpPlaying_ >= 0) {
                        synth::VoiceEvent out[kVoices];
                        applyEvents(out, alloc_.noteOff(arpPlaying_, out));
                        arpPlaying_ = -1;
                    }
                }
            } else {
                synth::VoiceEvent out[kVoices];
                applyEvents(out, alloc_.sustainPedal(down, out));
            }
        } else if (e.data1 == 120 || e.data1 == 123) allSoundOff(e.data1 == 120);
        break;
    case 0xD0: atRaw_ = (float)e.data1 / 127.0f; break;
    case 0xE0: bendRaw_ = e.bend(); break;
    default: break;
    }
}

void Engine::gateTrigger(long long step) {
    const Patch& p = *p_;
    lastStep_ = step;
    const float a = p.acc[(int)(((step % p.accLen) + p.accLen) % p.accLen)];
    if (a > 0.0f) {
        const float ac = clampf(1.0f - (1.0f - a) * ctx_.motion, 0.05f, 1.0f);
        gEnv_ = ac;
        gCut_ = ac;
        stepPos_ = samplePos;
        bool any = arpN_ > 0;
        for (int i = 0; i < kVoices && !any; ++i) any = v_[i].active && v_[i].gateOn;
        if (any && gateTrigCount < 64) gateTrigLog[gateTrigCount++] = (int)samplePos;
    }
    if (p.arp) arpStep();
}

void Engine::arpStep() {
    synth::VoiceEvent out[kVoices];
    if (arpN_ == 0) {
        if (arpPlaying_ >= 0) { applyEvents(out, alloc_.noteOff(arpPlaying_, out)); arpPlaying_ = -1; }
        return;
    }
    const int total = arpN_ * std::max(1, p_->arpOct);
    const int k = arpIdx_;
    int idx = k % total;
    switch (p_->arpMode) {   // E1
    case 1: idx = total - 1 - (k % total); break;
    case 2: { const int P = std::max(1, 2 * total - 2); const int j = k % P; idx = j < total ? j : P - j; break; }
    case 3:
        // uniform over the other steps: never the same note twice in a row
        if (total > 1 && arpLast_ >= 0 && arpLast_ < total)
            idx = (arpLast_ + 1 + (int)(arpRng_.nextU32() % (uint32_t)(total - 1))) % total;
        else idx = (int)(arpRng_.nextU32() % (uint32_t)total);
        break;
    default: break;
    }
    arpLast_ = idx;
    const int note = std::min(127, arpNotes_[idx % arpN_] + 12 * (idx / arpN_));
    ++arpIdx_;
    if (arpPlaying_ >= 0) applyEvents(out, alloc_.noteOff(arpPlaying_, out));
    applyEvents(out, alloc_.noteOn(note, arpVel_, out));
    arpPlaying_ = note;
    if (arpCount < 64) arpLog[arpCount++] = note;
}

void Engine::updateDerived(int m) {
    const Patch& p = *p_;
    float k[kNumMacros];
    for (int i = 0; i < kNumMacros; ++i) k[i] = m > 0 ? mac_[i].next(m) : mac_[i].cur;
    const float mw = ctx_.mw;
    VoiceCtx& c = ctx_;
    c.toneSt = MacroMap::toneSt(k[M_TONE]);
    c.fmMul = std::exp2((k[M_TONE] - 0.5f) * 2.0f);
    tiltHi_ = dbToGain((k[M_TONE] - 0.5f) * (p_->toneTilt ? 16.0f : 12.0f));
    tiltLo_ = dbToGain(-(k[M_TONE] - 0.5f) * 4.0f);
    c.motion = modern_ ? MacroMap::motionModern(k[M_MOTION]) : MacroMap::motion(k[M_MOTION]);
    c.life = modern_ ? std::fmax(0.0f, 2.0f * k[M_MOTION] - 1.0f) : 0.0f;
    c.snap = modern_ && p.aA <= 0.003f && p.strike() ? std::fmax(0.0f, 1.0f - 2.0f * k[M_ATTACK]) : 0.0f;
    const float atkMul = MacroMap::timeMul(k[M_ATTACK]), atkAdd = MacroMap::timeAdd(k[M_ATTACK], 0.25f);
    const float relMul = MacroMap::timeMul(k[M_RELEASE]), relAdd = MacroMap::timeAdd(k[M_RELEASE], 0.25f);
    c.riserBars = MacroMap::riserBars(k[M_ATTACK], p.riserBars);
    const bool envChanged = std::fabs(atkMul - c.atkMul) > 1e-3f * c.atkMul || std::fabs(relMul - c.relMul) > 1e-3f * c.relMul ||
                            std::fabs(atkAdd - c.atkAdd) > 1e-4f || std::fabs(relAdd - c.relAdd) > 1e-4f ||
                            std::fabs(mw - envMw_) > 0.01f;
    c.atkMul = atkMul; c.atkAdd = atkAdd; c.relMul = relMul; c.relAdd = relAdd;
    if (envChanged && m > 0) {
        envMw_ = mw;
        // released voices too: RELEASE can be turned while a tail rings
        for (int i = 0; i < kVoices; ++i) if (v_[i].active) v_[i].updateEnvelopes(c);
    }
    // riser (global part): progress of the furthest sounding riser voice
    // At key-up its drive and reverb stay with the ringing voice and fall over 0.4 s (they dropped 3-4 dB at once).
    float rp = 0;
    for (int i = 0; i < kVoices; ++i) if (v_[i].active) rp = std::fmax(rp, v_[i].riserP);
    if (m > 0 && rp < riserFx_) riserFx_ += (rp - riserFx_) * (1.0f - std::exp(-(float)m / (0.4f * (float)fs_)));
    else riserFx_ = rp;
    rp = riserFx_;
    // HEAT
    float hdb = MacroMap::heatDb(k[M_DRIVE]);
    if (hdb > 0.0f || p.mwHeatDb > 0 || p.riserHeat1 > 0) {
        hdb += p.mwHeatDb * mw;
        if (p.riser == Riser::Rise) hdb += p.riserHeat0 + (p.riserHeat1 - p.riserHeat0) * rp;
    }
    hdb = clampf(hdb, 0.0f, 48.0f);
    heatShown.store(hdb, std::memory_order_relaxed);
    heat_.setOpen(modern_ ? clampf(1.0f - hdb / 48.0f, 0.3f, 1.0f) : 0.0f);
    heatMixT_ = clampf(hdb / 1.5f, 0.0f, 1.0f);
    heatGT_ = Heat::gainFor(hdb);
    heatMkT_ = 1.0f;   // HEAT level-matches itself (RMS follower)
    if (p.voiceDriveDb > 0.0f) {
        const float rel = p.kDrv > 0.0f ? clampf(k[M_DRIVE] / p.kDrv, 0.0f, 1.5f) : 1.0f;
        c.voiceDrive = dbToGain(p.voiceDriveDb * rel);
        c.voiceDriveNorm = 1.0f / synth::fastTanh(c.voiceDrive);
        // DRIVE keeps the level: what the voice drive gains or loses against the patch's own setting is taken back
        if (modern_) c.voiceDriveNorm *= dbToGain(-0.25f * p.voiceDriveDb * (rel - 1.0f));
    }
    // SUB
    const float ks = k[M_SUB];
    c.subGain = MacroMap::subOn(ks) ? dbToGain(MacroMap::subDb(ks)) : dbToGain(-30.0f) * (ks / 0.02f);
    if (ks <= 0.0005f) c.subGain = 0;
    // SHIMMER / CLOUD
    shimT_ = clampf(MacroMap::shimM(k[M_SHIMMER]) + p.mwShim * mw, 0.0f, 0.5f);
    float cl = p.cloud > 0.0f ? std::fmin(1.0f, p.cloud * 2.0f * k[M_SHIMMER]) : 0.6f * std::fmax(0.0f, k[M_SHIMMER] - 0.5f) * 2.0f;
    cloudAmtT_ = clampf(cl + p.mwCloud * mw, 0.0f, 1.0f);
    // ECHO
    echoWetT_ = (modern_ ? MacroMap::echoWetModern(k[M_ECHO]) : MacroMap::echoWet(k[M_ECHO])) * (k[M_ECHO] < 0.02f ? k[M_ECHO] / 0.02f : 1.0f);
    echoFbT_ = clampf(MacroMap::echoFb(k[M_ECHO]) + p.mwEchoFb * mw, 0.0f, 0.85f);
    // SPACE
    float wet = MacroMap::spaceWet(k[M_SPACE], p.revWet);
    if (p.riser == Riser::Rise) wet += p.riserWet * rp;
    revWetT_ = clampf(wet, 0.0f, 0.85f);
    revRtT_ = std::fmin(40.0f, MacroMap::spaceRt(k[M_SPACE], p.revRt) * (1.0f + 1.5f * shimT_));
    dryT_ = 1.0f - 0.35f * revWetT_;
    // AIR / WIDTH / DUCK
    airAmtT_ = 0.5f * k[M_AIR] * k[M_AIR];
    width_ = k[M_WIDTH];
    wide_.setWidth(std::fmin(2.0f * width_, 1.0f) + 1.2f * std::fmax(0.0f, width_ - 0.5f));
    wide_.setSpread(0.6f * std::fmax(0.0f, 2.0f * width_ - 1.0f));
    monoHp_.setCutoff(160.0f * (1.0f + std::fmax(0.0f, 2.0f * width_ - 1.0f)));   // the opened side must not reach the bass
    duckT_ = k[M_DUCK];
    // VOLUME
    // the patch trim is applied before the FX (busTrim_); toneComp keeps TONE from acting as a volume knob
    outGainT_ = MacroMap::volGain(k[M_VOLUME]) * dbToGain(p.levelDb - p.toneComp * c.toneSt / 12.0f);
}

// what the editor shows
void Engine::publish(int nAct) {
    const auto rl = std::memory_order_relaxed;
    voicesActive.store(nAct, rl);
    const Patch& p = *p_;
    float pos = -1.0f, bars = ctx_.riserBars;
    if (p.riser == Riser::Rise || p.riser == Riser::Fall || p.riser == Riser::Swell)
        for (int i = 0; i < kVoices; ++i)
            if (v_[i].active && v_[i].gateOn) pos = std::fmax(pos, p.riser == Riser::Swell ? (float)v_[i].swPos : v_[i].riserP);
    riserShown.store(pos, rl);
    riserBarsShown.store(bars, rl);
    stepShown.store(p.gate && nAct > 0 ? (int)(((lastStep_ % p.accLen) + p.accLen) % p.accLen) : -1, rl);
    gateShown.store(p.gate ? gSm_ : 0.0f, rl);
    arpNoteShown.store(p.arp ? arpPlaying_ : -1, rl);
    limitShown.store(lim_.gain(), rl);
}

void Engine::renderChunk(float* L, float* R, int m) {
    const Patch& p = *p_;
    // controllers
    mw_.setTarget(std::fmax(std::fmax(mwRaw_, atRaw_), modern_ ? breathRaw_ : 0.0f));
    expr_.setTarget(modern_ ? exprRaw_ : 1.0f);
    const float ex0 = expr_.cur, exS = (expr_.next(m) - ex0) / (float)m;
    ctx_.mw = mw_.next(m);
    bend_.setTarget(bendRaw_);
    ctx_.bendSt = bend_.next(m) * p.bend;
    ctx_.driftOff = driftOff;
    ctx_.soloOscA = soloOscA;
    updateDerived(m);
    // riser manual scrub (mod wheel)
    if (p.mwRiser) {
        const float wT = mwRaw_ > 0.02f || ctx_.mw > 0.02f ? 1.0f : 0.0f;
        const float st = (float)m / (0.05f * (float)fs_);
        riserW_ = wT > riserW_ ? std::fmin(wT, riserW_ + st) : std::fmax(wT, riserW_ - st);
        riserMwP_ += (ctx_.mw - riserMwP_) * (1.0f - std::exp(-(float)m / (0.03f * (float)fs_)));
    } else riserW_ = 0;
    ctx_.riserManualW = riserW_;
    ctx_.riserManualP = riserMwP_;

    // gate
    if (p.gate) {
        const float tau = p.mwGateTau > 0 ? p.gateTau + (p.mwGateTau - p.gateTau) * ctx_.mw : p.gateTau;
        const float dec = std::exp(-1.0f / (tau * (float)fs_));
        const float cdec = std::exp(-1.0f / (p.gateCutTau * (float)fs_));
        ctx_.gateCut = gCut_;
        ctx_.stepSec = (float)((double)(samplePos - stepPos_) / fs_);
        const float depth = p.gateDepth;
        for (int i = 0; i < m; ++i) {
            gEnv_ *= dec;
            gCut_ *= cdec;
            gSm_ += (gEnv_ - gSm_) * gSmCoef_;
            gateBuf_[i] = (1.0f - depth) + depth * gSm_;
        }
        ctx_.gateAmp = gateBuf_;
    } else {
        ctx_.gateAmp = nullptr;
        ctx_.gateCut = 0;
    }

    std::memset(L, 0, sizeof(float) * (size_t)m);
    std::memset(R, 0, sizeof(float) * (size_t)m);
    int nAct = 0;
    for (int i = 0; i < kVoices + kFade; ++i) {
        Voice& v = v_[i];
        if (!v.active) continue;
        if (!v.render(ctx_, L, R, m)) {
            if (i < kVoices) alloc_.voiceFinished(i);
        } else {
            ++nAct;
            if (i < kVoices) alloc_.setVoiceLevel(i, v.level());
        }
    }
    publish(nAct);
    if (poison_) { poison_ = false; L[0] = std::nanf(""); }

    // ---------------- FX
    const float invM = 1.0f / (float)m;
    if (!fxBypass) {
        if (std::fabs(revRtT_ - revRtSet_) > 0.005f * revRtT_) { if (modern_) hall_.setDecay(revRtT_); else rev_.setDecay(revRtT_); revRtSet_ = revRtT_; }
        if (std::fabs(shimT_ - shimSet_) > 1e-4f) { if (modern_) hall_.setShimmer(shimT_, p.shimSt); else rev_.setShimmer(shimT_, p.shimSt); shimSet_ = shimT_; }
        if (std::fabs(echoFbT_ - echoFbSet_) > 1e-4f) { echo_.setFeedback(echoFbT_); echoFbSet_ = echoFbT_; }
        float et = synth::StereoDelay::syncSeconds(req_.echoTime > 0 ? echoTime(req_.echoTime).beats : p.echoBeats, ctx_.bpm);
        // slow tempos: a delay longer than the line (kEchoMaxSec) halves, so the echo stays on the grid
        while (et > kEchoMaxSec - 0.01f) et *= 0.5f;
        echoEt_ = et;
        echoShownSec.store(et, std::memory_order_relaxed);
        float mod = 0;
        if (echoMod) {
            echoModPh_ += 0.3f * (float)m / (float)fs_;
            echoModPh_ -= std::floor(echoModPh_);
            mod = 0.0012f * synth::fastSin2Pi(echoModPh_);
        }
        echo_.setTimes(et + mod, et - mod);
        // an FX that comes on under a held sound gets its input faded in (10 ms): the full level at once was a click that
        // went round and round in the delay lines. From silence it opens at once, so the first attack stays intact.
        const float in0 = prevAct_ > 0 ? 0.0f : 1.0f;
        if (!echoLive_ && echoWetT_ > 1e-5f) { echo_.reset(); echo_.snapTime(); echoLive_ = true; echoIn_ = in0; }
        if (!revLive_ && revWetT_ > 1e-5f) { if (modern_) hall_.reset(); else rev_.reset(); revLive_ = true; revIn_ = in0; }
    }
    prevAct_ = nAct;
    const float hgS = (heatGT_ - heatG_) * invM, hmS = (heatMkT_ - heatMk_) * invM, hxS = (heatMixT_ - heatMix_) * invM;
    const float ewS = (echoWetT_ - echoWet_) * invM, rwS = (revWetT_ - revWet_) * invM, drS = (dryT_ - dry_) * invM;
    const float ogS = (outGainT_ - outGain_) * invM, caS = (cloudAmtT_ - cloudAmt_) * invM;
    const float aiS = (airAmtT_ - airAmt_) * invM, duS = (duckT_ - duck_) * invM;
    const bool airOn = (airAmt_ > 1e-5f || airAmtT_ > 1e-5f) && !fxBypass;
    const bool wideOn = std::fabs(width_ - 0.5f) > 1e-4f && !fxBypass;
    const bool duckOn = duck_ > 1e-4f || duckT_ > 1e-4f;
    const bool tilt = p.filt == Filt::Off || p.toneTilt;
    float ex = ex0;
    const bool heatOn = heatMix_ > 1e-4f || heatMixT_ > 1e-4f;
    if (heatOn && !fxBypass) {   // MOTION also moves the HEAT tone (+-0.5 oct at 0.5, +-1 oct at 1)
        motionPh_ += 0.23f * (float)m / (float)fs_;
        motionPh_ -= std::floor(motionPh_);
        heat_.setToneOct(0.5f * ctx_.motion * synth::fastSin2Pi(motionPh_));
    }
    // post-HEAT growl (mod wheel): band-pass wah at mwGrowlRate plus a little AM
    const float growlAmt = p.mwGrowlSt > 0.0f ? ctx_.mw : 0.0f;
    float growlTri = 0.0f;
    if (growlAmt > 0.001f) {
        growlPh_ += p.mwGrowlRate * (float)m / (float)fs_;
        growlPh_ -= std::floor(growlPh_);
        growlTri = growlPh_ < 0.5f ? 4.0f * growlPh_ - 1.0f : 3.0f - 4.0f * growlPh_;
        const float fc = 700.0f * std::exp2(1.3f * growlTri);
        growlBp_[0].setCutoffFast(fc); growlBp_[1].setCutoffFast(fc);
    }
    const float growlGain = 1.0f + 0.3f * growlAmt * growlTri;
    const bool ensOn = p.ens > 0.0f;
    float peak = 0;
    for (int i = 0; i < m; ++i) {
        ex += exS; airAmt_ += aiS; duck_ += duS;
        float l = L[i] * busTrim_ * ex, r = R[i] * busTrim_ * ex;
        heatG_ += hgS; heatMk_ += hmS; heatMix_ += hxS;
        echoWet_ += ewS; revWet_ += rwS; dry_ += drS; outGain_ += ogS; cloudAmt_ += caS;
        if (!fxBypass) {
            heat_.process(l, r, heatG_, heatMix_, heatOn);
            if (growlAmt > 0.001f) {
                l = (l + 1.6f * growlAmt * growlBp_[0].process(l)) * growlGain;
                r = (r + 1.6f * growlAmt * growlBp_[1].process(r)) * growlGain;
            }
            if (airOn) air_.process(l, r, airAmt_);
            if (ensOn) {
                const float mid = 0.5f * (l + r), side = 0.5f * (l - r);
                float el, er;
                ens_.process(mid, el, er);
                l = el + side; r = er - side;
            }
            float cl = 0, cr = 0;
            cloud_.process(0.5f * (l + r), cloudAmt_, cl, cr);
            float wd = 1.0f;
            if (duckOn) {   // DUCK: echo and reverb step back while notes sound (up to 15 dB) and come up in the gaps
                const float a = std::fabs(l) + std::fabs(r);
                wetDuckEnv_ += (a - wetDuckEnv_) * (a > wetDuckEnv_ ? duckA_ : duckR_);
                wd = 1.0f - duck_ * 0.82f * std::fmin(1.0f, 4.0f * wetDuckEnv_);
            }
            float exl = 0, exr = 0;
            if (echoLive_) {
                echoIn_ = std::fmin(1.0f, echoIn_ + fxInStep_);
                exl = l * echoIn_; exr = r * echoIn_;
                echo_.process(exl, exr);
                const float a = std::fabs(l) + std::fabs(r);
                duckEnv_ += (a - duckEnv_) * (a > duckEnv_ ? duckA_ : duckR_);
                const float duck = echoDuck ? std::fmax(0.63f, 1.0f / (1.0f + duckEnv_)) : 1.0f;
                exl *= echoWet_ * duck * wd; exr *= echoWet_ * duck * wd;
            }
            float wl = 0, wr = 0;
            if (revLive_) {
                revIn_ = std::fmin(1.0f, revIn_ + fxInStep_);
                const float il = (l + exl + 0.7f * cl) * revIn_, ir = (r + exr + 0.7f * cr) * revIn_;
                if (modern_) {
                    hall_.process(il, ir, wl, wr);
                    // the hall mixes some of each side into the other so that the tail survives in mono. This gives part of
                    // the width back; the sum of both sides stays as it is
                    const float hm = 0.5f * (wl + wr), hs = 0.5f * kHallSide * (wl - wr);
                    wl = hm + hs; wr = hm - hs;
                } else rev_.process(il, ir, wl, wr);
                wl *= wd; wr *= wd;
            }
            const float cg = cloudAmt_ * 0.3f;
            l = l * dry_ + exl + cl * cg + wl * revWet_;
            r = r * dry_ + exr + cr * cg + wr * revWet_;
        }
        // the filters below turn a NaN into 0 and would hide it, while it lives on in the reverb's diffusers
        if (!(std::fabs(l) + std::fabs(r) < 1e6f)) { l = r = 0; nanFlag_ = true; }
        if (tilt) {
            const float lo = tiltL_.lp(l), ro = tiltR_.lp(r);
            l = lo * tiltLo_ + (l - lo) * tiltHi_;
            r = ro * tiltLo_ + (r - ro) * tiltHi_;
        }
        if (airOn) air_.shelf(l, r, airAmt_);
        if (wideOn) wide_.process(l, r);
        {   // bass mono-maker: the side signal is high-passed at 160 Hz. 2nd order with Q 0.5: the 4th-order filter of 1.0
            // turned the side by 180 degrees around 160 Hz, which moved 100-300 Hz to the opposite speaker
            const float mid = 0.5f * (l + r);
            const float side = monoHp_.process(0.5f * (l - r));
            l = mid + side; r = mid - side;
        }
        l = dcL_.process(l) * outGain_;
        r = dcR_.process(r) * outGain_;
        lim_.process(l, r);
        if (swStep_ != 0.0f) {
            swGain_ += swStep_;
            if (swGain_ <= 0.0f) { swGain_ = 0.0f; swStep_ = 0.0f; }
            if (swGain_ >= 1.0f) { swGain_ = 1.0f; swStep_ = 0.0f; }
        }
        l *= swGain_; r *= swGain_;
        if (!(std::fabs(l) < 10.0f) || !(std::fabs(r) < 10.0f)) { l = r = 0; nanFlag_ = true; }
        L[i] = l; R[i] = r;
        peak = std::fmax(peak, std::fmax(std::fabs(l), std::fabs(r)));
        if (++scopeDecim_ >= 2) {
            scopeDecim_ = 0;
            int w = scopeWrite.load(std::memory_order_relaxed);
            scopeL[w].store(l, std::memory_order_relaxed); scopeR[w].store(r, std::memory_order_relaxed);
            scopeWrite.store((w + 1) & (kScope - 1), std::memory_order_release);
        }
    }
    heatG_ = heatGT_; heatMk_ = heatMkT_; heatMix_ = heatMixT_;
    echoWet_ = echoWetT_; revWet_ = revWetT_; dry_ = dryT_; outGain_ = outGainT_; cloudAmt_ = cloudAmtT_;
    airAmt_ = airAmtT_; duck_ = duckT_;
    if (echoLive_ && echoWetT_ <= 1e-5f && echoWet_ <= 1e-5f) echoLive_ = false;
    if (revLive_ && revWetT_ <= 1e-5f && revWet_ <= 1e-5f) revLive_ = false;
    peakHold_ = std::fmax(peak, peakHold_ * 0.97f);
    outPeak.store(peakHold_, std::memory_order_relaxed);

    // silence gate
    if (nAct == 0 && peak < 1e-5f) {
        idleSamples_ += m;
        // wait 0.5 s plus anything a delay line can still play back into the silence: the echo's first tap
        // (up to 2.6 s; a short note before a long echo was cut off) and the cloud's grain reach (< 0.9 s)
        const double need = 0.5 + (echoLive_ ? (double)echoEt_ + 0.05 : 0.0) + (cloudAmt_ > 1e-4f ? 0.9 : 0.0);
        if (!idle_ && idleSamples_ > need * fs_) {
            idle_ = true;
            resetFx();
        }
    } else idleSamples_ = 0;
    if (nanFlag_) {
        // start over from silence: any filter or follower may hold the bad value, and so may the voices
        nanFlag_ = false;
        resetFx();
        peakHold_ = 0;
        for (auto& v : v_) { v.active = v.gateOn = false; v.amp.reset(); v.swStage = 0; }
        for (int i = 0; i < kVoices; ++i) alloc_.voiceFinished(i);
    }
}

void Engine::process(const MidiEvent* ev, int numEv, const Transport& tr, const float* macros, const Setup& su,
                     float* outL, float* outR, int n) {
    req_ = su;
    auto stale = [&] { return req_.patch != cur_ || req_.modern != modern_; };   // another patch or the other ERA
    for (int i = 0; i < kNumMacros; ++i) {
        mac_[i].setTarget(macros[i]);
        if (snapMacros_) mac_[i].snap();
    }
    if (snapMacros_) {
        snapMacros_ = false;
        if (stale()) applyPatch(req_);   // also lands the right patch immediately
        else {
            updateDerived(0);
            heatG_ = heatGT_; heatMk_ = heatMkT_; heatMix_ = heatMixT_;
            echoWet_ = echoWetT_; revWet_ = revWetT_; dry_ = dryT_; outGain_ = outGainT_; cloudAmt_ = cloudAmtT_;
            airAmt_ = airAmtT_; duck_ = duckT_;
        }
    }
    ctx_.bpm = (tr.valid && tr.bpm > 1.0) ? (float)tr.bpm : 120.0f;
    playing_ = tr.valid && tr.playing;
    // a bar has as many quarters as the host's time signature says (1.0 always counted 4)
    const float bq = (modern_ && tr.valid && tr.tsNum > 0 && tr.tsDen > 0) ? 4.0f * (float)tr.tsNum / (float)tr.tsDen : 4.0f;
    ctx_.barQuarters = clampf(bq, 1.0f, 16.0f);
    const double bpmD = ctx_.bpm;
    int pos = 0, e = 0;
    while (pos < n) {
        // patch switch state machine (before this position's events, so they land in the new patch)
        ppqNow_ = tr.ppq + (double)pos * bpmD / (60.0 * fs_);
        if (stale() && swState_ == 0) {
            bool sounding = false;
            for (auto& v : v_) sounding = sounding || v.active;
            if (idle_ && !sounding) applyPatch(req_);
            else { swState_ = 1; swStep_ = -1.0f / (0.008f * (float)fs_); }
        }
        if (swState_ == 1 && swGain_ <= 0.0f) {
            // notes that only sound because of the sustain pedal (key already up)
            int pedN = 0, pedNote[kVoices];
            float pedVel[kVoices];
            if (pedal_)
                for (int i = 0; i < kVoices; ++i)
                    if (v_[i].active && v_[i].gateOn && !keyDown_[v_[i].note] && pedN < kVoices) {
                        bool dup = false;
                        for (int q = 0; q < pedN; ++q) dup = dup || pedNote[q] == v_[i].note;
                        if (!dup) { pedNote[pedN] = v_[i].note; pedVel[pedN] = v_[i].vel; ++pedN; }
                    }
            applyPatch(req_);
            swState_ = 0;
            swStep_ = 1.0f / (0.008f * (float)fs_);
            // in the order they were pressed: a mono patch plays the last key, not the highest
            for (uint32_t done = 0, last = keyClock_;;) {
                int next = -1;
                for (int k = 0; k < 128; ++k)
                    if (keyDown_[k] && keyAge_[k] > done && keyAge_[k] <= last && (next < 0 || keyAge_[k] < keyAge_[next])) next = k;
                if (next < 0) break;
                const uint32_t age = keyAge_[next];
                noteOnInternal(next, keyVel_[next]);
                keyAge_[next] = age;
                done = age;
            }
            for (int q = 0; q < pedN; ++q) {   // replay and release: the re-armed pedal holds them
                noteOnInternal(pedNote[q], pedVel[q]);
                noteOffInternal(pedNote[q]);
            }
        }
        while (e < numEv && ev[e].offset <= pos) handleMidi(ev[e++]);
        int end = n;
        if (e < numEv) end = std::min(end, std::max(pos + 1, (int)ev[e].offset));
        end = std::min(end, pos + kChunk);
        if (swState_ == 1) {   // stop exactly where the fade reaches zero
            const int left = (int)std::ceil(swGain_ / -swStep_);
            if (left > 0) end = std::min(end, pos + left);
        }
        // gate / arp step clock
        if (p_->gate) {
            const double inc = bpmD / 60.0 / (double)p_->gateBeats / fs_;
            const double sp = playing_ ? (tr.ppq + (double)pos * bpmD / (60.0 * fs_)) / (double)p_->gateBeats : freePos_;
            const long long idx = (long long)std::floor(sp + 1e-7);
            if (idx != lastStep_) gateTrigger(idx);
            // the first key of an arp came late (played live): start in the first half of the running step at once
            else if (arpLate_ && sp - (double)idx < 0.5) gateTrigger(idx);
            arpLate_ = false;
            const double toNext = ((double)(idx + 1) - sp) / inc;
            const int k = std::max(1, (int)std::ceil(toNext - 1e-6));
            end = std::min(end, pos + k);
            if (!playing_) freePos_ += inc * (double)(end - pos);
        }
        if (idle_ && swState_ == 0 && swStep_ == 0.0f) {
            bool sounding = false;
            for (auto& v : v_) sounding = sounding || v.active;
            if (!sounding) {
                for (auto& s : mac_) s.snap();
                mw_.snap(std::fmax(std::fmax(mwRaw_, atRaw_), modern_ ? breathRaw_ : 0.0f));
                expr_.snap(modern_ ? exprRaw_ : 1.0f);
                bend_.snap(bendRaw_);
                std::memset(outL + pos, 0, sizeof(float) * (size_t)(end - pos));
                std::memset(outR + pos, 0, sizeof(float) * (size_t)(end - pos));
                publish(0);
                outPeak.store(0, std::memory_order_relaxed);
                samplePos += end - pos;
                pos = end;
                continue;
            }
            idle_ = false;
        }
        renderChunk(outL + pos, outR + pos, end - pos);
        samplePos += end - pos;
        pos = end;
    }
    while (e < numEv) handleMidi(ev[e++]);
}

} // namespace epoch
