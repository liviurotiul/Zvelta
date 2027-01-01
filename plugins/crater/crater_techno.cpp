// CRATER section C5: TECHNO. Rumble Kick, Dirty Rumble and Noise Blast are FROZEN: they must
// stay as they were approved (tests/frozen_figures.h). Their shapers use shape4xFrozen and their kick/rumble
// bus keeps its soft clip and peak limiter; nothing else in CRATER may use either.
#include "crater_chains.h"
#include "synth/filters_va.h"

namespace crater {
namespace {

// ------------------------------------------------------------------ frozen helpers
double kickF0(const Macros& m) {                    // KEY root in 38-62 Hz, else its fifth
    double f = midiHz(24 + m.key);
    while (f < 38) f *= 2;
    while (f >= 76) f *= 0.5;
    if (f < 62) return f;
    double g = f * 1.5;
    while (g >= 62) g *= 0.5;
    return g;
}
double rumbleLp(const Macros& m, double at05) { return m.dark <= 0.5 ? 800.0 * std::pow(at05 / 800.0, m.dark * 2) : at05 * std::pow(100.0 / at05, (m.dark - 0.5) * 2); }
void keyComb(Buf& x, double hz, double fb, double mix) {
    const double D = FS / hz;
    std::vector<double> y(x.size());
    for (size_t i = 0; i < x.size(); ++i) {
        const double p = (double)i - D;
        double d = 0;
        if (p >= 1) { const size_t j = (size_t)p; const double fr = p - (double)j; d = y[j] * (1 - fr) + y[j + 1 < i ? j + 1 : j] * fr; }
        y[i] = x[i] + fb * d;
    }
    for (size_t i = 0; i < x.size(); ++i) x[i] = (float)((1 - mix) * x[i] + mix * y[i] * (1 - fb));
}
double pumpEnv(double t, double B, double tauBeats) {    // the pump: closed at the kick, breathes back in, gone after 3 beats
    const double t0 = 0.06 * B;
    if (t < t0) return 0.0;
    double a = 1.0 - std::exp(-(t - t0) / (tauBeats * B));
    if (t > B) a *= dbg(-12.0 * (t - B) / B);
    if (t > 2.5 * B) a *= t >= 3 * B ? 0.0 : 0.5 + 0.5 * std::cos(kPi * (t - 2.5 * B) / (0.5 * B));
    return a;
}
// Flattens the rumble's own envelope inside the beat (gentle -2 dB slope), so pumpEnv alone shapes the beat
void flattenRumble(Buf& rum, double B) {
    Buf low = rum; lpN(low, 150, 2);
    const size_t n = rum.size(), hw = secs(0.05);
    std::vector<double> c(n + 1, 0.0), e(n), gn(n);
    for (size_t i = 0; i < n; ++i) c[i + 1] = c[i] + (double)low[i] * low[i];
    for (size_t i = 0; i < n; ++i) { const size_t a = i > hw ? i - hw : 0, b = std::min(n, i + hw); e[i] = std::sqrt((c[b] - c[a]) / (double)(b - a)) + 1e-9; }
    const size_t i0 = secs(0.1 * B), i1 = std::min(n - 1, secs(1.0 * B));
    double ref = 0;
    for (size_t i = i0; i <= i1; ++i) ref = std::max(ref, e[i]);
    for (size_t i = 0; i < n; ++i) {
        const size_t j = std::min(std::max(i, i0), i1);
        gn[i] = std::min(dbg(12), std::max(dbg(-12), ref * dbg(-2.0 * (double)(j - i0) / (double)(i1 - i0)) / e[j]));
    }
    const double a = std::exp(-1.0 / (0.04 * FS));
    double y = gn[0];
    for (size_t i = 0; i < n; ++i) { y = a * y + (1 - a) * gn[i]; gn[i] = y; }
    y = gn[n - 1];
    for (size_t i = n; i-- > 0;) { y = a * y + (1 - a) * gn[i]; gn[i] = y; }
    for (size_t i = 0; i < n; ++i) rum[i] = (float)(rum[i] * gn[i]);
    normalize(rum);
}
// The kick/rumble bus: soft clip (2 dB), then up to 0 dBTP into a peak limiter at -1.5 dBFS, true peak <= -1.2.
// Both parts are mono. kick is run through the same gains, so rumble = bus - kick and SPACE can turn it down.
void kickBus(const Buf& kick, const Buf& rumble, RenderOut& out) {
    St x = dual(kick); addTo(x, rumble);
    Buf k = kick; k.resize(x.size());
    const Biquad dc = Biquad::hp(10);
    filt(x.L, dc); filt(k, dc);
    const double pk = peakAbs(x.L);
    scale(x.L, 1.0 / pk); scale(k, 1.0 / pk);
    tanhDrive(x.L, 2.0, 1.0); tanhDrive(k, 2.0, 1.0);
    filt(x.L, dc); filt(k, dc);
    x.R = x.L;
    double g0 = 1.0 / truePeak(x);
    scale(x, g0);
    const size_t n = x.size(), la = secs(0.0015);
    const double ceil = dbg(-1.5), aR = std::exp(-1.0 / (0.060 * FS));
    std::vector<double> g(n, 1.0);
    for (size_t i = 0; i < n; ++i) { const double p = std::fabs((double)x.L[i]); if (p > ceil) g[i] = ceil / p; }
    for (size_t i = n - 1; i-- > 0;) g[i] = std::min(g[i], g[i + 1] + (1.0 - g[i + 1]) / (double)la);
    double cur = 1.0;
    for (size_t i = 0; i < n; ++i) { cur = std::min(g[i], aR * cur + (1 - aR)); g[i] = cur; x.L[i] = (float)(x.L[i] * cur); }
    x.R = x.L;
    const double tp = truePeak(x), g1 = tp > dbg(-1.2) ? dbg(-1.2) / tp : 1.0;
    if (g1 != 1.0) scale(x, g1);
    for (size_t i = 0; i < n; ++i) k[i] = (float)(k[i] * g0 * g[i] * g1);
    out.dry = dual(k);
    out.wet = std::move(x);
    addTo(out.wet, out.dry, -1.0);
    out.dry.resize(std::min(n, kick.size() + secs(0.05)));
    for (size_t i = out.dry.size(); i < n; ++i) { out.wet.L[i] += k[i]; out.wet.R[i] += k[i]; }   // the bus filter's inaudible rest
}

// The rumble's level: `ref` dB under the knock is where the clipped body sits. The soft layer has less rumble
double rumbleGain(const RenderCtx& c, double ref) {
    const double p = c.m.pump, db = p <= 0.0 ? -120.0 : p < 0.5 ? -8.0 - 48.0 * (0.5 - p) : -8.0 + 12.0 * (p - 0.5);
    return dbg(db - ref - (c.soft ? 4.0 : 0.0));
}
// The kick is gone by 0.6 beat
void releaseKick(Buf& k, double B) {
    envMulX(k, [B](double t) { const double a = 0.32 * B, e = 0.6 * B; if (t < a) return 1.0; const double u = 0.5 + 0.5 * std::cos(kPi * std::min(1.0, (t - a) / (e - a))); return u * u; });
    normalize(k);
}
// One short kick on the rumble's pitch, driven into a dark mono hall. RT 2 .. 3.5 (rt) .. 5 s with SIZE
IrSpec rumbleHall(const Macros& m, double rt, uint64_t seed) {
    IrSpec s;
    s.rt100 = rt * (m.size < 0.5 ? 0.57 + 0.86 * m.size : 1.0 + 0.86 * (m.size - 0.5));
    s.rt1k = s.rt100 * 0.7; s.rt8k = s.rt100 * 0.25; s.lpHz = 2500; s.hpHz = 25; s.coherence = 1.0;
    s.attackMs = 2; s.modDb = 6; s.modHz = 2.0; s.seed = seed + 11;
    return s;
}
void ladderLp(Buf& x, double fc, float res, float drive) {
    synth::LadderFilter f;
    f.setSampleRate((float)FS); f.setMode(synth::LadderFilter::LP24);
    f.setCutoff((float)fc); f.setResonance(res); f.setDrive(drive); f.setBassComp(0.6f);
    for (float& v : x) v = f.process(v);
}

// C5 Rumble Kick: a 909 into a clipper, and one short kick through a distorted, key-tuned reverb that pumps to the tempo
void rumbleKick(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 51;
    Rng r(seed);
    const double B = m.beat(), f0 = kickF0(m), root = f0 < 45.0 ? 2.0 * f0 : f0, dec40 = std::min(0.26, 0.6 * B);
    // ---- kick
    Buf k = body(f0, 30, 0.006, 5, 0.022, 10.0, 20.0, 0.6 * B + 0.02);
    addTo(k, crack(r, 0.5, 4000, 12000), dbg(-20 + c.crackDb()));
    Buf knock = k;                                      // the clean attack stays above the clipped body
    filt(k, Biquad::peak(300, 0.9, 4.0));
    { const double g = dbg(9 + 18 * m.dirt), lim = dbg(-1); shape4xFrozen(k, [g, lim](double x) { return std::max(-lim, std::min(lim, asymTanh(g * x, 0.1))); }); }
    hpN(k, 20, 2);
    const double hold = std::min(0.22 * B, dec40 * 0.4);
    envMulX(k, [hold, B](double t) { return t < hold ? 1.0 : dbg(-30.0 * (t - hold) / (0.3 * B)); });
    envMulX(knock, [](double t) { return t < 0.004 ? 1.0 : std::exp(-(t - 0.004) / 0.006); });
    scale(k, dbg(-6.5));
    addTo(k, knock);
    filt(k, {Biquad::lp(9000), Biquad::peak(500, 1.0, -3), Biquad::peak(135, 2.0, -4)});
    releaseKick(k, B);
    c.check();
    // ---- rumble, tuned to the kick's own pitch
    Buf w;
    {
        Buf train = body(root, 12, 0.003, 0, 0.03, 0.03, 0.3, 0.6);
        train.resize(train.size() + secs(3 * B));
        const double pre = dbg(24);
        shape4xFrozen(train, [pre](double x) { return std::tanh(pre * x); });
        w = convolve(train, *irFor(rumbleHall(m, 3.5, seed), &c.cancel), 0, &c.cancel).L;
    }
    normalize(w);           // over the whole reverb tail
    c.check();
    w.resize(std::min(w.size(), secs(3 * B) + secs(0.6)));   // only 3 beats are kept
    { const double pd = dbg(6 + 14 * m.dirt); shape4xFrozen(w, [pd](double x) { return 0.7 * std::tanh(pd * x) + 0.3 * (double)synth::foldback((float)(pd * x * 0.5)); }); }
    keyComb(w, root, 0.55, 0.5);
    ladderLp(w, rumbleLp(m, 250.0), 0.45f, 1.5f);
    normalize(w);
    { const double gp = dbg(4 + 6 * m.dirt); shape4xFrozen(w, [gp](double x) { return std::tanh(gp * x); }); }
    lpN(w, 500, 2); hpN(w, 30, 4);
    w.resize(secs(3 * B));
    normalize(w);
    flattenRumble(w, B);
    // ---- pump and bus
    const double tau = 0.04 + 0.12 * m.pump, g = rumbleGain(c, 4.5);
    envMulX(w, [&](double t) { return g * pumpEnv(t, B, tau); });
    w.resize(secs(3 * B + 0.05));
    kickBus(k, w, out);
}

// C#5 Dirty Rumble: a 12-bit tom-kick, and a folded rumble whose mid band echoes in 1/16 notes
void dirtyRumble(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 52;
    Rng r(seed);
    const double B = m.beat(), f0 = kickF0(m), root = f0 < 45.0 ? 2.0 * f0 : f0, dec40 = std::min(0.26, 0.6 * B);
    // ---- kick: an octave above f0, falling onto it
    Buf k = body(f0, 12, 0.04, 14, 0.004, 0.03, dec40 * 0.8, 0.6 * B + 0.02);
    addTo(k, body(150, 6, 0.006, 0, 0.01, 0.005, 0.07, 0.12), 0.45);
    addTo(k, crack(r, 0.8, 2500, 9000), dbg(-18 + c.crackDb()));
    Buf knock = k;
    { const double g = dbg(12 + 18 * m.dirt); shape4xFrozen(k, [g](double x) { return asymTanh(g * x, 0.15); }); }
    envMulX(knock, [](double t) { return t < 0.003 ? 1.0 : std::exp(-(t - 0.003) / 0.008); });
    scale(k, dbg(-8.5));
    addTo(k, knock);
    { synth::BitCrusher bc; bc.setSampleRate((float)FS); bc.setBits(12); bc.setRate(26040.0f); for (float& v : k) v = bc.process(v); }
    filt(k, {Biquad::hp(20), Biquad::peak(275, 1.2, -4), Biquad::lp(11000)});
    releaseKick(k, B);
    c.check();
    // ---- rumble
    Buf w;
    {
        Buf train = body(root, 12, 0.003, 0, 0.03, 0.03, 0.3, 0.6);
        train.resize(train.size() + secs(3 * B));
        const double pre = dbg(28);
        shape4xFrozen(train, [pre](double x) { return 0.5 * (double)synth::foldback((float)(pre * x * 0.12)) + 0.5 * std::tanh(pre * x); });
        w = convolve(train, *irFor(rumbleHall(m, 3.0, seed), &c.cancel), 0, &c.cancel).L;
    }
    normalize(w);
    c.check();
    w.resize(std::min(w.size(), secs(3 * B) + secs(0.6)));
    { const double pd = dbg(8 + 14 * m.dirt); shape4xFrozen(w, [pd](double x) { return 0.6 * std::tanh(pd * x) + 0.4 * (double)synth::foldback((float)(pd * x * 0.6)); }); }
    keyComb(w, root, 0.7, 0.7);
    filt(w, Biquad::peak(root, 10.0, 9.0));                  // re-centres the pitch the foldback smeared
    for (int i = 0; i < 2; ++i) ladderLp(w, rumbleLp(m, 400.0), 0.4f, 2.0f);
    { const double gg = dbg(6); shape4xFrozen(w, [gg](double x) { return std::tanh(gg * x); }); }
    lpN(w, 700, 2);
    {   // the 1/16 grind sits in the mid band only: in the lows it would pull the pitch along with the tempo
        Buf lo, rest, mi, hi;
        lr4Split(w, 200, lo, rest); lr4Split(rest, 1000, mi, hi);
        const size_t D = secs(B / 4);
        for (size_t i = D; i < mi.size(); ++i) mi[i] += 0.35f * mi[i - D];
        for (size_t i = 0; i < w.size(); ++i) w[i] = 1.3f * lo[i] + 1.4f * mi[i] + 0.15f * hi[i];
    }
    hpN(w, 30, 4);
    w.resize(secs(3 * B));
    normalize(w);
    flattenRumble(w, B);
    const double tau = 0.01 + 0.12 * m.pump, g = rumbleGain(c, 4.5);
    envMulX(w, [&](double t) { return g * pumpEnv(t, B, tau); });
    w.resize(secs(3 * B + 0.05));
    kickBus(k, w, out);
}

// A5 Noise Blast: brown-ish noise through a falling low-pass, driven and gated to half a bar
void noiseBlast(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    const double gate = 2.0 * m.beat();
    Rng r(41);
    St s(secs(gate + 0.6));
    const size_t n = s.size();
    Buf g01 = gaussBuf(r, 2 * n);
    synth::Svf a[2], b[2];
    for (int k = 0; k < 2; ++k) {
        a[k].setSampleRate((float)FS); a[k].setMode(synth::Svf::LP); a[k].setQ(1.4f);
        b[k].setSampleRate((float)FS); b[k].setMode(synth::Svf::LP); b[k].setQ(0.6f);
    }
    double p0 = 0, p1 = 0;
    for (size_t i = 0; i < n; ++i) {
        const double t = (double)i / FS, n0 = g01[2 * i], n1 = g01[2 * i + 1];
        const double fc = 250.0 + 1700.0 * std::exp(-t / (gate * 0.35));
        p0 = 0.97 * p0 + 0.25 * n0; p1 = 0.97 * p1 + 0.25 * (0.4 * n0 + 0.9 * n1);
        for (int k = 0; k < 2; ++k) { a[k].setCutoffFast((float)fc); b[k].setCutoffFast((float)(fc * 1.3)); }
        const double e = (1 - std::exp(-t / 0.004)) * dbg(-22.0 * t / gate);
        s.L[i] = (float)(b[0].process(a[0].process((float)p0)) * e);
        s.R[i] = (float)(b[1].process(a[1].process((float)p1)) * e);
    }
    c.check();
    hpN(s, 150, 4);
    normalize(s);
    const double g = dbg(8 + 10 * m.dirt), k = 1.0 / std::tanh(g);
    for (Buf* p : {&s.L, &s.R}) shape4xFrozen(*p, [g, k](double x) { return k * std::tanh(g * x); });
    lpN(s, 4500, 4); hpN(s, 120, 4);
    envMulX(s, [gate](double t) { return t < gate ? 1.0 : 0.5 + 0.5 * std::cos(kPi * std::min(1.0, (t - gate) / 0.04)); });
    monoBelow(s, 250);
    out.dry = std::move(s);
}

// ------------------------------------------------------------------ building blocks of the other techno hits
// The genre's clipper: an asymmetric tanh into a hard ceiling. db drives a peak of 1
struct Clip {
    float g, b, t, k;
    Clip(double db, double bias) : g((float)dbg(db)), b((float)bias), t((float)std::tanh(bias)), k((float)(1.0 / (1.0 - std::tanh(bias)))) {}
    float operator()(float x) const { float y = (ftanh(g * x + b) - t) * k; y = y < -1.f ? -1.f : y; return y > 1.f ? 1.f : y; }
};
// The whole hit through one clipper with a push in the mids; its own clean attack stays, `attack` times the body, on top
void slam(const RenderCtx& c, St& x, double driveDb, double pushHz, double pushDb, double attack, double holdMs, double tauMs) {
    if (!c.m.sub) hpN(x, 130, 4);               // before the clipper: taking the lows out of a clipped wave would only leave its peaks
    normalize(x);
    St knock = x;
    knock.resize(std::min(x.size(), secs((holdMs + 10 * tauMs) * 1e-3)));
    envMulX(knock, [&](double t) { return t < holdMs * 1e-3 ? 1.0 : std::exp(-(t - holdMs * 1e-3) / (tauMs * 1e-3)); });
    filt(x, Biquad::peak(pushHz, 0.8, pushDb));
    normalize(x);
    shape4x(x, Clip(driveDb, 0.12));
    hpN(x, 28, 2);
    addTo(x, knock, attack);
    fadeOutAt(x, x.size(), 0.04);               // the drive lifts the end of the layers, too: without this they would be cut off
}
// A space that is driven itself: send -> hall -> static saturation -> a low-pass falling from lp0 to lp1. Peak 1
St drivenSpace(const RenderCtx& c, const Buf& send, const IrSpec& s, double maxSec, double driveDb, double lp0, double lp1, double tau) {
    St w = convolve(send, *irFor(s, &c.cancel), secs(maxSec), &c.cancel);
    c.check();
    normalize(w);
    tanhDrive(w, driveDb, 1.0);
    const double lr = std::log(lp0 / lp1);
    tvFilter(w, SV_LP, [&](double t) { return lp1 * std::exp(lr * std::exp(-t / tau)); }, 0.707, 1);
    normalize(w);
    return w;
}
IrSpec concrete(double rt, double lpHz, double coherence, uint64_t seed) {     // hard parallel walls: dense, early, mid-heavy
    IrSpec s;
    s.rt100 = rt * 0.8; s.rt1k = rt; s.rt8k = rt * 0.45; s.lpHz = lpHz; s.hpHz = 110; s.coherence = coherence;
    s.attackMs = 1; s.modDb = 2; s.modHz = 1.5; s.seed = seed; s.regular = true;
    s.er = 24; s.erT0 = 0.006; s.erT1 = 0.075; s.erDb = -4; s.erSeed = seed + 1;
    return s;
}
void smear(Buf& x, double ms, float g) {                                        // Schroeder allpass
    const size_t D = secs(ms * 1e-3);
    Buf y = Buf::raw(x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = -g * x[i] + (i >= D ? x[i - D] + g * y[i - D] : 0.f);
    x = std::move(y);
}
// Mono lows; and with SUB off the high-pass now, so that the level is set for what is left
void finishLows(const RenderCtx& c, RenderOut& o) {
    for (St* s : {&o.dry, &o.wet}) { monoBelow(*s, 200); if (!c.m.sub) hpN(*s, 110, 4); }
}
double expAfter(double t, double hold, double tau) { return t < hold ? 1.0 : std::exp(-(t - hold) / tau); }

// D5 Warehouse Slam: a low snare, a ragged clap and a thud in one clipper, thrown into a concrete room that clips too
void warehouseSlam(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 61;
    Rng r(seed);
    const auto ring = tonalPeaks(mid(*c.snare), 120.0, 400.0, 1);
    St hit = varispeed(*c.snare, ring.empty() ? -6.0 : shiftToKey(ring[0], m.key, -9.0, -3.0, -6.0));     // down onto the KEY root or fifth
    hit.resize(secs(0.5));
    envMul(hit, [](double t) { return expAfter(t, 0.05, 0.075); });
    normalize(hit);
    {   // the stick keeps its real pitch
        St st = *c.snare; st.resize(secs(0.04));
        hpN(st, 1500, 4);
        envMulX(st, [](double t) { return expAfter(t, 0.012, 0.006); });
        addTo(hit, st, 0.55 / std::max(1e-9, peakAbs(st)));
    }
    {   // four strokes, each hand a little late and a little different
        const double at[4] = {0.0, 0.0082, 0.0171, 0.0290}, lv[4] = {0.8, 0.55, 0.65, 1.0}, tau[4] = {0.0035, 0.004, 0.004, 0.045};
        St clap(secs(0.35));
        for (int k = 0; k < 4; ++k) {
            const size_t n = secs(std::min(0.35 - at[k], tau[k] * 9));
            Buf M = gaussBuf(r, n), S = gaussBuf(r, n);
            for (Buf* b : {&M, &S}) { filt(*b, {Biquad::bp(1050 + 90 * k, 0.9), Biquad::hp(500)}); envMulX(*b, [&](double t) { return std::exp(-t / tau[k]); }); normalize(*b); }
            St b = dual(M); addTo(b.L, S, 0.35); addTo(b.R, S, -0.35);
            addTo(clap, b, lv[k], secs(at[k]));
        }
        addTo(hit, clap, dbg(-5));
    }
    addTo(hit, body(keyIn(m, 46, 92), 15, 0.010, 4, 0.03, 0.02, 0.17, 0.35), dbg(-1));
    slam(c, hit, 7 + 18 * m.dirt, 1100, 5, dbg(5 + c.crackDb()), 2.5, 5);
    filt(hit, {Biquad::peak(330, 1.0, -2.5), Biquad::peak(3300, 1.5, -2.5), Biquad::lp(geo3(m.dark, 12000, 8000, 4500))});
    normalize(hit);
    c.check();
    Buf send = mid(hit);
    hpN(send, 130, 2);
    for (double f : tonalPeaks(send, 100, 700, 2)) filt(send, Biquad::peak(f, 4.0, -10));     // the room rings, not the drum in it
    const double rt = 1.5 * sizeMul(m);
    out.wet = drivenSpace(c, send, concrete(rt, 7500, 0.35, seed), rt * 1.5, 3 + 14 * m.dirt, geo3(m.dark, 9000, 5500, 3000), geo3(m.dark, 3200, 1500, 700), 0.3);
    scale(out.wet, dbg(-8));
    out.dry = std::move(hit);
    finishLows(c, out);
}

// D#5 Echo Bomb: a driven snare, then dotted eighths that get darker and wider apart, and a hall behind them
void echoBomb(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 63;
    const double step = 0.75 * m.beat();
    St hit = *c.snare;                                                          // unpitched: the SYNTH snare already sits on the KEY fifth
    hit.resize(secs(0.6));
    envMul(hit, [](double t) { return expAfter(t, 0.09, 0.09); });
    Buf send = mid(hit);
    slam(c, hit, 7 + 16 * m.dirt, 900, 4, dbg(c.crackDb()), 2, 5);
    filt(hit, {Biquad::peak(350, 1.2, -2), Biquad::lp(geo3(m.dark, 13000, 9000, 5500))});
    normalize(hit);
    {   // a tight, dark booth right behind the hit: the bomb, before the echoes take over
        IrSpec b = concrete(0.55 * (0.6 + 0.8 * m.size), geo3(m.dark, 6000, 3800, 2000), 0.4, seed + 10);
        St w = convolve(mid(hit), *irFor(b, &c.cancel), secs(0.9), &c.cancel);
        addTo(hit, w, dbg(-7) / peakAbs(w));
        normalize(hit);
    }
    // ---- the echo: tape-like, every pass is driven, filtered and smeared once more
    std::vector<Biquad> q = hpStages(170, 2);
    for (double f : tonalPeaks(send, 120, 800, 2)) q.push_back(Biquad::peak(f, 5.0, -8));     // or the snare's ring adds up into a drone
    filt(send, q);
    normalize(send);
    const double fb = geo3(m.size, 0.42, 0.66, 0.78), lp0 = geo3(m.dark, 6500, 3600, 1700), drive = 2 + 12 * m.dirt;
    St echo;
    const double spread[7] = {5.3, 11.9, 3.7, 8.3, 13.1, 6.7, 9.7};             // ms; no two passes ring at the same place
    double fade = 1.0;
    for (int k = 1; fade > 0.004; ++k) {
        const double g = fade;
        fade = std::pow(fb, k) * (1.0 - smooth01((k * step - 4.0) / 3.5));      // whatever is left of the feedback is gone after 7.5 s
        send.resize(std::min(send.size() + secs(0.06), secs(1.0)));
        smear(send, spread[k % 7], k & 1 ? 0.38f : -0.38f);
        tanhDrive(send, drive, 1.0);
        filt(send, {Biquad::lp(std::max(700.0, lp0 * std::pow(0.82, k - 1)), 0.6), Biquad::hp(120, 0.6)});
        normalize(send);
        const double pan = 0.42 * std::min(1.0, 0.4 + 0.2 * k) * (k & 1 ? 1 : -1);
        addTo(echo.L, send, g * std::sqrt(1 - pan), secs(k * step));
        addTo(echo.R, send, g * std::sqrt(1 + pan), secs(k * step));
    }
    const size_t en = std::max(echo.L.size(), echo.R.size());
    echo.resize(en);
    c.check();
    IrSpec s;
    s.rt1k = 2.4 * sizeMul(m); s.rt100 = s.rt1k * 0.8; s.rt8k = s.rt1k * 0.4; s.lpHz = 5000; s.hpHz = 150; s.coherence = 0.3; s.attackMs = 25; s.modDb = 1.5; s.seed = seed; s.regular = true;
    s.lenSec = s.rt1k * 1.2;
    Buf hs = mid(echo);
    addTo(hs, mid(hit), 0.5);
    hpN(hs, 200, 2);
    St hall = convolve(hs, *irFor(s, &c.cancel), en + secs(1.0), &c.cancel);
    lpN(hall, geo3(m.dark, 5000, 2600, 1200), 2);
    scale(echo, dbg(-4) / peakAbs(echo));
    addTo(echo, hall, dbg(-14) / peakAbs(hall));
    q.clear();
    for (double f : tailResonances(echo, 3 * step, 9 * step, 150, 1500, 4)) q.push_back(Biquad::peak(f, 7.0, -9));
    if (!q.empty()) filt(echo, q);
    out.wet = std::move(echo);
    out.dry = std::move(hit);
    finishLows(c, out);
}

// E5 Driven 909 Bomb: two falling triangles and two noises, as in the machine, into an overdriven desk; hall cut at half a bar
void driven909(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 65;
    Rng r(seed);
    const size_t n = secs(0.6);
    Buf tone(n);
    double p1 = 0, p2 = 0;
    for (size_t i = 0; i < secs(0.4); ++i) {
        const double t = (double)i / FS, e = std::exp(-t / 0.011);
        p1 += 168 * (1 + 1.1 * e) / FS; p2 += 263 * (1 + 0.8 * e) / FS;
        const double tri1 = std::asin(std::sin(2 * kPi * p1)) * (2 / kPi), tri2 = std::asin(std::sin(2 * kPi * p2)) * (2 / kPi);
        tone[i] = (float)((tri1 * std::exp(-t / 0.050) + 0.55 * tri2 * std::exp(-t / 0.032)) * rcos01(t / 0.0004));
    }
    Buf w = gaussBuf(r, n), w2 = gaussBuf(r, n), air = w;
    filt(w, {Biquad::lp(7500), Biquad::hp(700)}); filt(w2, {Biquad::lp(7500), Biquad::hp(900)}); filt(air, {Biquad::hp(3500), Biquad::lp(11000)});
    envMulX(w, [](double t) { return 0.75 * std::exp(-t / 0.020) + 0.5 * std::exp(-t / 0.095); });
    envMulX(w2, [](double t) { return std::exp(-t / 0.095); });
    envMulX(air, [](double t) { return std::exp(-t / 0.045); });
    normalize(w); normalize(w2); normalize(air); normalize(tone);
    St hit = dual(tone);
    addTo(hit, w, 0.60); addTo(hit, air, 0.20);
    addTo(hit.L, w2, 0.16); addTo(hit.R, w2, -0.16);
    addTo(hit, crack(r, 0.8, 2500, 12000), 0.35 * dbg(c.crackDb()));
    slam(c, hit, 9 + 18 * m.dirt, 1500, 4, dbg(4 + c.crackDb()), 2, 4);
    filt(hit, {Biquad::peak(420, 1.0, -2), Biquad::peak(3600, 1.5, -2), Biquad::lp(geo3(m.dark, 13000, 9000, 5000))});
    normalize(hit);
    c.check();
    const double cut = 2.0 * m.beat(), rt = 2.2 * sizeMul(m);
    Buf send = mid(hit);
    filt(send, hpStages(320, 4)); filt(send, Biquad::peak(268, 3.0, -9));       // the drum stays out of the hall: no note rings on
    IrSpec s;
    s.rt1k = rt; s.rt100 = rt * 0.7; s.rt8k = rt * 0.5; s.lpHz = 7000; s.hpHz = 200; s.coherence = 0.3; s.attackMs = 6; s.modDb = 1.5; s.seed = seed; s.regular = true;
    s.er = 16; s.erDb = -6; s.erSeed = seed + 1;
    s.lenSec = std::min(rt * 1.4, std::ceil((cut + 0.1) * 4) / 4);
    out.wet = drivenSpace(c, send, s, cut + 0.1, 4 + 12 * m.dirt, geo3(m.dark, 8000, 4800, 2600), geo3(m.dark, 3600, 1900, 900), 0.35);
    scale(out.wet, dbg(-9 + 9 * (m.size - 0.5)));                               // the cut fixes the length, so SIZE is also how much hall there is
    envMul(out.wet, [cut](double t) { return 1.0 - rcos01((t - cut) / 0.045); });
    out.wet.resize(std::min(out.wet.size(), secs(cut + 0.046)));
    out.dry = std::move(hit);
    finishLows(c, out);
}

// F5 Rumble Impact: a sub, a clipped drum and a burst of grit, and the drum once more through a hall, a distortion and 48 dB/oct
void rumbleImpact(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 67;
    Rng r(seed);
    const double fs = keyIn(m, 34.0, 68.0), fb = 2.0 * fs, rt = 3.0 * sizeMul(m);
    St hit = dual(body(fb, 14, 0.007, 5, 0.022, 0.09, 0.5, 0.9));
    {   // grit: band-limited noise that is gone in 60 ms, a little wide
        Buf a = gaussBuf(r, secs(0.4)), b = gaussBuf(r, secs(0.4));
        for (Buf* x : {&a, &b}) { filt(*x, {Biquad::hp(350), Biquad::lp(4200), Biquad::peak(900, 1.0, 4)}); envMulX(*x, [](double t) { return 0.8 * std::exp(-t / 0.012) + 0.4 * std::exp(-t / 0.055); }); normalize(*x); }
        shape4x(a, Clip(4 + 14 * m.dirt, 0.12)); shape4x(b, Clip(4 + 14 * m.dirt, 0.12));
        slam(c, hit, 8 + 16 * m.dirt, 300, 4, dbg(3), 4, 6);
        addTo(hit, a, 0.42); addTo(hit.L, b, 0.16); addTo(hit.R, b, -0.16);     // its own clipper: in the drum's it would vanish under the lows
    }
    addTo(hit, crack(r, 0.7, 2500, 9000), 0.3);
    filt(hit, {Biquad::peak(500, 1.0, -2), Biquad::lp(geo3(m.dark, 9000, 6000, 3500))});
    normalize(hit);
    c.check();
    // ---- the rumble: tuned to the body, stereo above 150 Hz
    Buf send = body(fb, 12, 0.004, 0, 0.03, 0.02, 0.12, 0.25);
    tanhDrive(send, 14, 1.0);
    Buf g = gaussBuf(r, secs(0.12));
    filt(g, {Biquad::hp(200), Biquad::lp(2500)}); envMulX(g, [](double t) { return std::exp(-t / 0.02); });
    addTo(send, g, 0.8 / peakAbs(g));
    IrSpec s;
    s.rt100 = rt; s.rt1k = rt * 0.75; s.rt8k = rt * 0.3; s.lpHz = 3000; s.hpHz = 40; s.coherence = 0.3; s.attackMs = 5; s.modDb = 2; s.modHz = 1.6; s.seed = seed; s.lenSec = rt * 1.4; s.regular = true;
    St w = convolve(send, *irFor(s, &c.cancel), 0, &c.cancel);
    c.check();
    normalize(w);
    const float g1 = (float)dbg(10 + 18 * m.dirt);
    const double fc = geo3(m.dark, 1600, 800, 320);
    shape4x(w, [g1](float x) { const float y = g1 * x; return 0.65f * ftanh(y) + 0.35f * fsin2pi(0.16f * y); });
    for (Buf* x : {&w.L, &w.R}) keyComb(*x, fb, 0.5, 0.4);
    filt(w, Biquad::highShelf(140, 10.0, 0.6));                                // the sub owns the lows, the rumble the growl over them
    lpN(w, fc, 8, 1.3);
    normalize(w);
    tanhDrive(w, 3 + 6 * m.dirt, 1.0);
    filt(w, {Biquad::hp(m.sub ? 48 : 70), Biquad::hp(48), Biquad::lp(fc * 1.6)});
    normalize(w);
    const double fall = 26.0 / rt;                                              // the drive holds the hall up: a steady fall on top
    envMul(w, [fall](double t) { return dbg(-fall * t); });
    scale(w, dbg(-6));
    if (m.sub) addTo(hit, subLayer(fs * 1.5, fs, 0.02, 0.004, 1.9 * geo3(m.size, 0.55, 1.0, 1.4), 3.5), dbg(-4));
    out.wet = std::move(w);
    out.dry = std::move(hit);
    finishLows(c, out);
}

// F#5 Concert 808 Bomb: a long, warm 808 that is dry, and a hall that hears only what is above 410 Hz
void concert808(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 69;
    Rng r(seed);
    const double f0 = keyIn(m, 36.0, 72.0);
    Buf k = body(f0, 14, 0.004, 5, 0.012, 0.12, 1.5, 3.2);                      // the glide is over in 40 ms
    {   // even and odd harmonics, so it is heard on small speakers
        const Buf clean = k;
        shape4x(k, Clip(5 + 14 * m.dirt, 0.25));
        hpN(k, 20, 2); lpN(k, 1400, 2);
        addTo(k, clean, 0.5);
    }
    normalize(k);
    const Buf click = crack(r, 1.2, 1200, 7000);
    Buf slap = gaussBuf(r, secs(0.25));
    filt(slap, {Biquad::hp(380), Biquad::lp(5000), Biquad::peak(750, 0.9, 4)});
    envMulX(slap, [](double t) { return std::exp(-t / 0.018) * rcos01(t / 0.0006); });
    normalize(slap);
    St hit = dual(k);
    addTo(hit, slap, 0.38); addTo(hit, click, 0.30);
    filt(hit, Biquad::lp(geo3(m.dark, 11000, 7000, 4000)));
    normalize(hit);
    c.check();
    // the arena. 10 s is the cap: above SIZE 0.5 the walls get harder and the hall louder and later instead
    const double up = std::max(0.0, m.size - 0.5) * 2, rt = 10.0 * std::min(1.0, 0.3 + 1.4 * m.size);
    IrSpec s;
    s.rt1k = rt * (0.8 + 0.2 * up); s.rt100 = rt; s.rt8k = rt * (0.3 + 0.2 * up); s.lpHz = 6000; s.hpHz = 300; s.coherence = 0.3; s.attackMs = 30; s.modDb = 1.5; s.modHz = 0.4; s.seed = seed; s.regular = true;
    s.lenSec = std::min(rt * 1.1, 9.0); s.er = 14; s.erT0 = 0.02; s.erT1 = 0.12; s.erDb = -7; s.erSeed = seed + 1;
    Buf send = k;
    addTo(send, slap, 0.9);
    hpN(send, 410, 4);
    send = delayed(send, 0.018 + 0.03 * up);
    out.wet = drivenSpace(c, send, s, std::min(rt, 9.0), 1 + 6 * m.dirt, geo3(m.dark, 6500, 4000, 2200), geo3(m.dark, 2200, 1100, 600), 0.8);
    scale(out.wet, dbg(-12.5 + 4 * up));
    fadeOutAt(out.wet, out.wet.size(), 0.1);
    out.dry = std::move(hit);
    finishLows(c, out);
}

// A resonating pipe: a comb whose loop is damped by a one-pole; tuned at its fundamental including the filter's delay
Buf pipe(const Buf& x, double hz, double t60, double dampHz, size_t n) {
    const double w = 2 * kPi * hz / FS, a = 1.0 - std::exp(-2 * kPi * dampHz / FS), b = 1.0 - a;
    const double lpDelay = std::atan2(b * std::sin(w), 1 - b * std::cos(w)) / w, D = FS / hz - lpDelay;
    const double mag = a / std::sqrt(1 - 2 * b * std::cos(w) + b * b), g = std::min(0.9995, std::pow(10.0, -3.0 / (hz * t60)) / mag);
    const size_t d0 = (size_t)D;
    const double fr = D - (double)d0;
    // third-order Lagrange, so pitch and brightness do not depend on where D falls between two samples
    const double h0 = -fr * (fr - 1) * (fr - 2) / 6, h1 = (fr + 1) * (fr - 1) * (fr - 2) / 2, h2 = -(fr + 1) * fr * (fr - 2) / 2, h3 = (fr + 1) * fr * (fr - 1) / 6;
    Buf y(n);
    double z = 0;
    for (size_t i = 0; i < n; ++i) {
        double v = 0;
        if (i > d0 + 2) v = h0 * y[i - d0 + 1] + h1 * y[i - d0] + h2 * y[i - d0 - 1] + h3 * y[i - d0 - 2];
        z += a * (v - z);
        y[i] = (float)((i < x.size() ? (double)x[i] : 0.0) + g * z);
    }
    return y;
}

// G5 Resonator Hit: a steel pipe on the KEY root, its fifth and octave, and upper partials taken from the key's minor
// scale, struck with a noise burst and overdriven. The partials are no harmonics of the root: that is the metal in it
void resonatorHit(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 71;
    Rng r(seed);
    const double f = keyIn(m, 98.0, 196.0), t60 = 2.0 * geo3(m.size, 0.45, 1.0, 1.8), damp = geo3(m.dark, 5200, 2800, 1300);
    const size_t n = secs(std::min(4.0, t60 * 1.25));
    Buf ex = gaussBuf(r, secs(0.05));
    envMulX(ex, [](double t) { return std::exp(-t / 0.004); });
    filt(ex, {Biquad::hp(90), Biquad::lp(7500), Biquad::lowShelf(260, 9.0)});  // the root leads
    normalize(ex);
    ex[0] += 0.3f;
    St ring;
    ring.L = pipe(ex, f * 0.9988, t60, damp, n); ring.R = pipe(ex, f * 1.0012, t60, damp, n);
    {
        const Buf fifth = pipe(ex, f * 1.4983, t60 * 0.55, damp, n), oct = pipe(ex, f * 2.0, t60 * 0.7, damp * 1.3, n);
        addTo(ring.L, fifth, 0.40); addTo(ring.R, fifth, 0.30); addTo(ring.L, oct, 0.22); addTo(ring.R, oct, 0.34);
    }
    hpN(ring, f * 0.8, 2);
    normalize(ring);
    c.check();
    {
        const double st[] = {27, 34, 39, 43, 46, 51, 55, 58};                   // b3, b7, b3, 5, b7, b3, 5, b7 over the root
        std::vector<Mode> md;
        for (int k = 0; k < 8; ++k) {
            Mode q;
            q.f = f * std::pow(2.0, st[k] / 12.0) * (1 + 0.0012 * r.bip()); q.fR = q.f * (1 + 0.0015 * r.bip());
            q.amp = (0.6 + 0.4 * r.uni()) * std::pow(0.86, k); q.t60 = t60 * 0.55 * std::pow(0.78, k); q.pan = 0.6 * r.bip();
            md.push_back(q);
        }
        const St mt = modal(md, std::min((double)n / FS, t60 * 0.8), 0.2);
        addTo(ring, mt, 0.24 / peakAbs(mt));
    }
    slam(c, ring, 5 + 18 * m.dirt, 600, 2, dbg(-3), 3, 6);
    lpN(ring, geo3(m.dark, 11000, 7000, 3600), 2);
    normalize(ring);
    if (m.sub) addTo(ring, body(f * 0.5, 10, 0.006, 3, 0.02, 0.03, 0.22, 0.5), dbg(-5));
    normalize(ring);
    Buf send = mid(ring);
    hpN(send, 220, 2);
    c.check();
    const double rt = 1.6 * sizeMul(m);
    out.wet = drivenSpace(c, send, concrete(rt, 6500, 0.3, seed), (double)n / FS + 0.4 * rt, 2 + 6 * m.dirt, geo3(m.dark, 7000, 4200, 2200), geo3(m.dark, 3000, 1600, 800), 0.4);
    scale(out.wet, dbg(-12));
    out.dry = std::move(ring);
    finishLows(c, out);
}

// G#5 Factory Clank: a thick plate that is hit, bounces twice, and is recorded far too hot into 12 bits
void factoryClank(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 73;
    Rng r(seed);
    const double ringMul = geo3(m.size, 0.5, 1.0, 2.0);
    St hit(secs(1.2));
    const double at[3] = {0.0, 0.043, 0.071}, lv[3] = {1.0, 0.36, 0.17};
    double rnd[40];
    for (double& v : rnd) v = r.uni();
    for (int s = 0; s < 3; ++s) {                                               // every bounce hits the same plate somewhere else
        std::vector<Mode> md;
        for (int k = 0; k < 40; ++k) {
            const int i = 1 + k % 5, j = 1 + k / 5;
            Mode q;
            q.f = 118.0 * (i * i * 0.92 + j * j * 1.31) * (1 + 0.03 * (rnd[k] - 0.5));
            q.fR = q.f * (1 + 0.004 * r.bip());
            q.amp = std::exp(-0.5 * std::pow(std::log2(q.f / 1100.0) / 1.5, 2.0)) * (0.6 + 0.4 * std::fabs(std::sin(kPi * i * (0.31 + 0.13 * s)) * std::sin(kPi * j * (0.27 + 0.09 * s))));
            q.t60 = ringMul * 0.42 * std::pow(std::max(q.f, 500.0) / 500.0, -geo3(m.dark, 0.15, 0.4, 0.9)) * (0.85 + 0.3 * r.uni());
            q.pan = 0.5 * r.bip();
            md.push_back(q);
        }
        const St p = modal(md, 1.1, 0.08);
        addTo(hit, p, lv[s] / peakAbs(p), secs(at[s]));
        Buf ex = gaussBuf(r, secs(0.03));
        filt(ex, {Biquad::hp(900), Biquad::lp(8000)});
        envMulX(ex, [](double t) { return std::exp(-t / 0.0022); });
        addTo(hit, ex, 0.6 * lv[s] * dbg(c.crackDb()) / peakAbs(ex), secs(at[s]));
        c.check();
    }
    {   // something on it is loose: a 90 Hz noise shakes the ring, so its partials blur and no single note is left hanging
        for (Buf* x : {&hit.L, &hit.R}) {
            Buf sh = gaussBuf(r, x->size());
            lpN(sh, 90, 2);
            scale(sh, 1.0 / rms(sh));
            for (size_t i = 0; i < x->size(); ++i) { const float u = synth::clampf((float)i / 720.f, 0.f, 1.f); (*x)[i] *= 1.f + u * (0.80f * ftanh(sh[i]) - 0.35f); }
        }
    }
    addTo(hit, body(88, 14, 0.005, 5, 0.015, 0.008, 0.10, 0.2), 0.9);
    slam(c, hit, 6 + 20 * m.dirt, 1300, 5, dbg(c.crackDb()), 2, 4);
    normalize(hit);
    for (Buf* x : {&hit.L, &hit.R}) {
        synth::BitCrusher bc;
        bc.setSampleRate((float)FS); bc.setBits((float)(14 - 4 * m.dirt)); bc.setRate((float)geo3(m.dirt, 44000, 26040, 12000));
        for (float& v : *x) v = bc.process(v);
    }
    filt(hit, {Biquad::hp(40), Biquad::peak(3500, 1.2, -3), Biquad::lp(geo3(m.dark, 13000, 7500, 3200))});
    normalize(hit);
    Buf send = mid(hit);
    hpN(send, 250, 2);
    const double rt = 0.7 * sizeMul(m);
    out.wet = drivenSpace(c, send, concrete(rt, 6000, 0.25, seed), 0.6 + rt, 3 + 10 * m.dirt, geo3(m.dark, 7000, 4500, 2400), geo3(m.dark, 3600, 2200, 1100), 0.15);
    scale(out.wet, dbg(-12));
    out.dry = std::move(hit);
    finishLows(c, out);
}

// A#5 Reverse Rumble: the Rumble Kick's rumble as one long tail for playing backwards. It opens up towards the bar and
// already pumps on the beats, so the Rumble Kick you play on the bar takes over the same movement
void reverseRumble(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 51;
    const double B = m.beat(), f0 = kickF0(m), root = f0 < 45.0 ? 2.0 * f0 : f0, len = 3.3;
    Buf src = body(root, 12, 0.003, 0, 0.03, 0.01, 0.09, 0.2);                 // short: a wide enough band that the tail never fades out by chance
    tanhDrive(src, 24, 1.0);
    IrSpec s = rumbleHall(m, 3.5, seed);
    s.coherence = 0.45; s.lpHz = 3500; s.modDb = 2; s.modHz = 0.8; s.regular = true;
    St w = fromPeak(convolve(src, *irFor(s, &c.cancel), secs(len + 0.4), &c.cancel), 0.02, 0.03, 0.3);
    c.check();
    w.resize(secs(len));
    normalize(w);
    const float pd = (float)dbg(14 + 14 * m.dirt);
    shape4x(w, [pd](float x) { const float y = pd * x; return 0.7f * ftanh(y) + 0.3f * fsin2pi(0.16f * y); });
    const double lp = rumbleLp(m, 250.0) * 1.4, open = lp * 5.0;
    for (Buf* x : {&w.L, &w.R}) keyComb(*x, root, 0.55, 0.5);
    filt(w, Biquad::highShelf(500, 7.0, 0.6));
    tvFilter(w, SV_LP, [&](double t) { return lp + (open - lp) * std::exp(-t / 0.45); }, 0.9, 2);
    filt(w, Biquad::highShelf(110, 11.0, 0.6));                                // growl over weight: it must be heard before the kick, not felt
    normalize(w);
    tanhDrive(w, 3 + 6 * m.dirt, 1.0);
    hpN(w, 35, 4);
    // the pump, seen from the bar backwards: full just before every beat, down right after it
    const double depth = 24.0 * m.pump, tau = 0.10 + 0.14 * m.pump;
    envMulX(w, [&](double t) {
        const double ph = 1.0 - (t / B - std::floor(t / B));                    // playing time since the last beat, 0 .. 1
        return dbg(-depth * std::exp(-ph / tau) * rcos01(ph * B / 0.008));
    });
    normalize(w);
    out.dry = std::move(w);
    // the level curve is the engine's, so SIZE decides how early it comes in: from a late snatch to a slow, long build
    out.swellDb = -geo3(m.size, 46, 34, 24); out.swellExp = geo3(m.size, 1.4, 1.1, 0.95);
}

constexpr uint32_t kRumble = D_SIZE | D_DARK | D_DIRT | D_PUMP | D_KEY | D_TEMPO, kSD3 = D_SIZE | D_DARK | D_DIRT;
const SoundDef kDefs[] = {
    {84, "Rumble Kick",    "Hard techno kick; its rumble pumps with your tempo.",                  S_TECHNO, K_HIT, CH_LOW, V_PUMP, kRumble, F_NO_TAIL | F_FIXED | F_PEAK | F_RAW, 0, 0, 0, rumbleKick},
    {85, "Dirty Rumble",   "The industrial one: a crushed tom-kick with a 1/16 grind.",            S_TECHNO, K_HIT, CH_LOW, V_PUMP, kRumble, F_NO_TAIL | F_FIXED | F_PEAK | F_RAW, 0, 0, 0, dirtyRumble},
    {86, "Warehouse Slam", "A distorted snare slam in a concrete room.",                           S_TECHNO, K_HIT, CH_BOMB, V_DRIVE, kSD3 | D_KEY | D_SNARE, 0, 0, 0, 0, warehouseSlam},
    {87, "Echo Bomb",      "A snare into a dark dotted-eighth delay.",                             S_TECHNO, K_HIT, CH_BOMB, V_DRIVE, kSD3 | D_SNARE | D_TEMPO, 0, 0, 0, 0, echoBomb},
    {88, "Driven 909 Bomb","An overdriven 909 snare, its hall cut at half a bar.",                 S_TECHNO, K_HIT, CH_BOMB, V_DRIVE, kSD3 | D_TEMPO, 0, 0, 0, 0, driven909},
    {89, "Rumble Impact",  "A hit into a distorted wet hall: the drop hit.",                       S_TECHNO, K_HIT, CH_SELF, V_SIZE, kSD3 | D_KEY, 0, 0, 0, 0, rumbleImpact},
    {90, "Concert 808",    "An 808 in a ten-second hall.",                                         S_TECHNO, K_HIT, CH_SELF, V_SIZE, kSD3 | D_KEY, F_GRIT, 0, 0, 0, concert808},
    {91, "Resonator Hit",  "A metal resonator struck in the key.",                                 S_TECHNO, K_HIT, CH_SELF, V_GAIN, kSD3 | D_KEY, F_GRIT, 0, 0, 0, resonatorHit},
    {92, "Factory Clank",  "A short, crushed industrial clank.",                                   S_TECHNO, K_HIT, CH_SELF, V_DRIVE, kSD3, 0, 0, 0, 0, factoryClank},
    {93, "Noise Blast",    "Dark noise, gated to half a bar.",                                     S_TECHNO, K_HIT, CH_SELF, V_DRIVE, D_DIRT | D_TEMPO, F_PEAK | F_FIXED, 0, 0, 0, noiseBlast},
    {94, "Reverse Rumble", "The rumble backwards, pumping up to the bar. Play Rumble Kick there.",  S_TECHNO, K_SWELL, CH_SELF, V_SWELL, kRumble, 0, 0, 3.0, 84, reverseRumble},
};
} // namespace
SoundTable technoSounds() { return {kDefs, (int)(sizeof kDefs / sizeof *kDefs)}; }
} // namespace crater
