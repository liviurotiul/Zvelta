// CRATER section C3: RISERS. Every riser runs through renderRiser (crater_chains.h).
#include "crater_sources.h"
#include "synth/filters_va.h"

namespace crater {
namespace {

// Dark Air's layers: three noise bands (body, mid, air) that drift on their own, the air arriving last, plus a faint
// in-key whistle that follows the body band. Also the base of Vacuum.
St darkAirLayers(const RenderCtx& c, uint64_t seed, double darker = 0) {
    Macros m = c.m;
    m.dark = std::min(1.0, m.dark + darker);
    const RiserTime T(m);
    const size_t N = T.n;
    Rng r(seed * 101 + 9);
    const double dg = m.dark - 0.5, f1m = geo3(m.dark, 1.5, 1.0, 0.5), fRes = keyIn(m, 64.0, 128.0);
    struct Band { double f0, f1, gam, Q; };
    const Band bands[3] = {{250, 1200, 1.4, 1.5}, {600, 4000, 2.0, 2.0}, {5000, 8000, 2.5, 0.707}};
    St out;
    for (int ch = 0; ch < 2; ++ch) {
        c.check();
        Rng rn(seed * 977 + 13 + (uint64_t)ch * 7919);
        Buf x = gaussBuf(rn, N), sum(N), bodyBand;
        { Pink pk; for (size_t i = 0; i < N; ++i) x[i] = (float)pk.next(x[i]); }
        for (int b = 0; b < 3; ++b) {
            const Band& bd = bands[b];
            const Drift dr(r, 0.1, 0.3);
            const double gam = bd.gam + dg, f1 = std::min(16000.0, bd.f1 * (b == 0 ? 1.0 : f1m)), lr = std::log2(f1 / bd.f0);
            const auto fc = [&](double t) { return bd.f0 * std::exp2(lr * std::pow(T.u(t), gam) + 0.5 * dr.at(t)); };
            Buf y = x;
            if (b < 2) tvFilter(y, SV_BP, fc, bd.Q, 1);
            else { hpN(y, 4000, 4); tvFilter(y, SV_LP, fc, 0.707, 2); }
            if (b == 1) {   // phaser, 0.2 Hz, 4 all-pass stages, mixed 50 %
                double z[4] = {0, 0, 0, 0}, v4[4] = {0, 0, 0, 0};
                const auto coef = [&](double t) { const double tn = std::tan(kPi * 400.0 * std::exp2(2.5 * (0.5 + 0.5 * std::sin(2 * kPi * 0.2 * t + ch))) / FS); return (tn - 1) / (tn + 1); };
                double a0 = coef(0);
                for (size_t i = 0; i < N; i += kCtl) {
                    const double a1 = coef((double)(i + kCtl) / FS), d = (a1 - a0) / kCtl;
                    const size_t e = std::min(N, i + kCtl);
                    double a = a0;
                    for (size_t j = i; j < e; ++j, a += d) {
                        double v = y[j];
                        for (int k = 0; k < 4; ++k) { const double o = a * v + z[k] - a * v4[k]; z[k] = v; v4[k] = o; v = o; }
                        y[j] = (float)(0.5 * y[j] + 0.5 * v);
                    }
                    a0 = a1;
                }
            }
            const double rm = std::max(rms(y), 1e-12);
            const Drift lv(r, 0.12, 0.35);
            envMul(y, [&](double tt) {
                const double t = T.u(tt), g = b == 0 ? 1.0 : b == 1 ? dbg(-3) * smooth01((t - 0.15) / 0.3) : dbg(-6) * std::pow(smooth01((t - 0.5) / 0.5), 2.0);
                return dbg(lv.at(tt)) * g / rm;
            });
            addTo(sum, y);
            if (b == 0) bodyBand = std::move(y);
        }
        Buf r30(N), r10(N);     // the whistle: Q falls from 30 to 10 while it rises
        for (double mul : {4.0, 6.0, 8.0}) {
            Buf y = bodyBand; filt(y, Biquad::bp(fRes * mul, 30.0)); addTo(r30, y);
            Buf z = bodyBand; filt(z, Biquad::bp(fRes * mul, 10.0)); addTo(r10, z);
        }
        const double k30 = 1.0 / std::max(1e-12, rms(r30)), k10 = 1.0 / std::max(1e-12, rms(r10));
        envMul(r30, [&](double t) { return (1 - T.u(t)) * k30; });
        envMul(r10, [&](double t) { return T.u(t) * k10; });
        addTo(r30, r10);
        addTo(sum, r30, dbg(-9) * rms(bodyBand) / std::max(1e-12, rms(r30)));
        (ch ? out.R : out.L) = std::move(sum);
    }
    return out;
}

// C3 Dark Air
void darkAir(const RenderCtx& c, RenderOut& out) {
    Riser s; s.seed = 41; s.gainDb = 28; s.gainExp = 1.8; s.modIsFilter = true;
    s.dipRise = std::pow(7.7, c.m.bars * c.m.bpb / 16.0); s.dipFloor = 10000.0 / s.dipRise;      // the same gesture at every length
    renderRiser(c, darkAirLayers(c, 41), s, out, gridGesture(RiserTime(c.m), c.m.bpb, 0, 4, 7));
}

// Riser oscillators run in blocks of 16 samples: constant step inside a block, exact phase between blocks.
constexpr size_t kH = 16;

// ------------------------------------------------------------------ C#3 Vacuum: the suck before the drop
// Dark Air a little darker over the last half only, a sub falling two octaves to the root, the low-pass closing over the
// last 1/8 note and a hard stop 1/16 note before the bar. The hole is for the hit, so there is no hangover.
void vacuum(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    const RiserTime T(m);
    Riser s; s.seed = 46; s.gapBeats = 0.25; s.stopMs = 3; s.closeBeats = 0.5; s.hallRt = 2.0; s.subDb = -12; s.modIsFilter = true;
    St x = darkAirLayers(c, 46, 0.15);
    envMul(x, [&](double t) { return smooth01((t / T.sec - 0.5) / 0.12); });
    Buf sub(T.n);
    if (m.sub) {
        const double fr = keyIn(m, 32.0, 64.0), Np = T.n - s.gapBeats * T.beat * FS;
        double ph = 0;
        for (size_t i = 0; i < (size_t)Np; i += kH) {
            const double inc = fr * std::exp2(2.0 * std::pow(1.0 - (double)i / Np, 1.6)) / FS;
            for (size_t k = 0; k < kH && i + k < T.n; ++k) sub[i + k] = fsin2pi((float)(ph + inc * (double)k));
            ph += inc * kH; ph -= std::floor(ph);
        }
        envMul(sub, [&](double t) {
            const double tp = std::min(1.0, t * FS / Np), bl = T.beatsLeft(t) - s.gapBeats;
            return dbg(-22.0 * (1.0 - tp)) * smooth01(tp / 0.1) * (bl < 0.5 ? rcos01(bl / 0.5) : 1.0);
        });
    }
    renderRiser(c, std::move(x), s, out, gridGesture(T, m.bpb, s.gapBeats), &sub);
}

// ------------------------------------------------------------------ D3 Tension: a string / brass cluster bending into KEY
inline float saw(float p, float dt, float idt) {        // band-limited (polyBLEP), p in [0, 1 + 16 dt)
    p = p >= 1.f ? p - 1.f : p;
    const float a = p * idt, b = (p - 1.f) * idt;
    const float c1 = p < dt ? a + a - a * a - 1.f : 0.f, c2 = p > 1.f - dt ? b * b + b + b + 1.f : 0.f;
    return 2.f * p - 1.f - c1 - c2;
}
void tension(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 42;
    const RiserTime T(m);
    const size_t N = T.n;
    Riser s; s.seed = seed; s.hallRt = 4.0; s.sendStart = -8; s.sendEnd = -14; s.gainDb = 26; s.gainExp = 2.2; s.hpLo = 120; s.hpHi = 300; s.flatten = true;
    s.hangRt = 1.5; s.hangHp = 300; s.hangLp = 1200; s.subDb = -24;
    Rng r(seed);
    const double f0 = keyIn(m, 130.0, 260.0), vf[3] = {1.0, std::exp2(1.0 / 12.0), 2.0}, vstart[3] = {0.0, 0.125, 0.25}, tLast = 1.0 - 1.0 / m.bars;
    const size_t nb = N / kH + 1;
    std::vector<float> bend(nb), wide(nb);      // shared by all voices: octaves below the target, detune in cents
    for (size_t j = 0; j < nb; ++j) {
        const double t = std::min(1.0, (double)(j * kH) / (double)N);
        bend[j] = (float)(std::pow(t, 1.3) - 1.0); wide[j] = (float)(12.0 + 18.0 * smooth01((t - tLast) / std::max(1e-9, 1.0 - tLast)));
    }
    St x(N);
    for (int v = 0; v < 3; ++v) {
        c.check();
        for (int j = 0; j < 6; ++j) {
            const double off = -1.0 + 2.0 * j / 5.0, pan = (j % 2 ? 1 : -1) * (0.3 + 0.5 * std::fabs(off));
            const float gl = (float)std::sqrt(0.5 * (1 - pan)), gr = (float)std::sqrt(0.5 * (1 + pan));
            const Drift dr(r, 0.15, 0.6);
            double ph = r.uni();
            for (size_t i = (size_t)(vstart[v] * (double)N) / kH * kH; i < N; i += kH) {
                const size_t b = i / kH;
                const double dt = f0 * vf[v] * (double)fexp2(bend[b] + (float)((off * wide[b] + 3.0 * dr.at((double)i / FS)) / 1200.0)) / FS;
                const float a = (float)(smooth01(((double)i / (double)N - vstart[v]) / 0.125) * (v == 1 ? 0.8 : 1.0));
                const float p = (float)ph, d = (float)dt, id = 1.f / d;
                const size_t k1 = std::min(kH, N - i);
                float *L = x.L.data() + i, *R = x.R.data() + i;
                for (size_t k = 0; k < k1; ++k) { const float y = a * saw(p + d * (float)(int)k, d, id); L[k] += gl * y; R[k] += gr * y; }
                ph += dt * kH; ph -= std::floor(ph);
            }
        }
    }
    {   // bow noise follows the cluster
        Rng rn(seed * 3 + 1);
        const double lev = rms(x.L);
        for (Buf* b : {&x.L, &x.R}) {
            Buf nz = gaussBuf(rn, N);
            filt(nz, Biquad::bp(3000, 0.7));
            const double k = dbg(-26) * lev / std::max(1e-12, rms(nz));
            envMul(nz, [&](double t) { return k * smooth01(T.u(t) / 0.125); });
            addTo(*b, nz);
        }
    }
    filt(x, Biquad::peak(900, 1.2, 4.0));
    const double gam = 1.8 + (m.dark - 0.5), lpEnd = geo3(m.dark, 9000, 6000, 3200);
    tvFilter(x, SV_LP, [&](double t) { return 1200.0 * std::pow(lpEnd / 1200.0, std::pow(T.u(t), gam)); }, 0.707, 2);
    lpN(x, 7800, 2);
    normalize(x);
    tanhDrive(x, 4.0, 1.0);
    // bow tremolo: 1/8 -> 1/32 notes, 10 -> 50 % deep
    auto trem = std::make_shared<std::vector<float>>(N / kCtl + 3);
    double ph = 0;
    for (size_t j = 0; j < trem->size(); ++j) {
        const double t = std::min(1.0, (double)(j * kCtl) / (double)N), depth = 0.1 + 0.4 * std::pow(t, 1.2);
        (*trem)[j] = (float)(1.0 - depth * (0.5 - 0.5 * std::cos(2 * kPi * ph)));
        ph += 2.0 * std::pow(4.0, std::pow(t, 1.5)) / T.beat * kCtl / FS; ph -= std::floor(ph);
    }
    const auto mod = [trem](double t) { return (double)(*trem)[std::min(trem->size() - 1, (size_t)(t * FS / kCtl + 0.5))]; };
    // inverted sub: an octave down to the root, gone 1/8 note before the bar so the drop owns the low end
    Buf sub(N);
    if (m.sub) {
        const double fr = keyIn(m, 32.0, 64.0);
        double p = 0;
        for (size_t i = 0; i < N; i += kH) {
            const double inc = fr * std::exp2(1.0 - (double)i / (double)N) / FS;
            for (size_t k = 0; k < kH && i + k < N; ++k) sub[i + k] = fsin2pi((float)(p + inc * (double)k));
            p += inc * kH; p -= std::floor(p);
        }
        envMul(sub, [&](double t) {
            const double u = T.u(t), bl = T.beatsLeft(t);
            return dbg(-18.0 * (1.0 - std::pow(u, 1.5))) * smooth01(u / 0.1) * (bl > 1.0 ? 1.0 : bl > 0.5 ? rcos01((bl - 0.5) / 0.5) : 0.0);
        });
    }
    c.check();
    renderRiser(c, std::move(x), s, out, mod, &sub);
}

// ------------------------------------------------------------------ D#3 Endless: a Shepard-Risset glissando that resolves on KEY
void endless(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 43;
    const RiserTime T(m);
    const size_t N = T.n;
    Riser s; s.seed = seed; s.hallRt = 5.0; s.sendStart = -8; s.sendEnd = -12; s.gainDb = 27; s.hpLo = 60; s.flatten = true;
    s.hangRt = 1.5; s.hangHp = 300; s.hangLp = 1200;
    const double oct = std::min((double)m.bars, std::max(1.0, m.bars / 2.0)), fL = keyIn(m, 32.0, 64.0);    // an octave per 2 bars, at least one
    constexpr int K = 7;
    double ph[K];
    for (int k = 0; k < K; ++k) ph[k] = 0.1 * k;
    float ga[K] = {0};                          // each partial's level at the end of the last block
    St x(N);
    for (size_t i = 0; i < N; i += kH) {
        const double t = (double)i / (double)N, bl = T.beatsLeft((double)i / FS), wl = bl >= 1.0 ? 0.0 : rcos01(1.0 - bl);
        const double p = 1.0 - t, p1 = 1.0 / T.beats, u1 = p / p1;
        const double pos = -oct * (p >= p1 ? p : p1 * (2.0 * u1 * u1 - u1 * u1 * u1));      // eases out over the last beat: arrives ON the key
        const size_t k1 = std::min(kH, N - i);
        float *L = x.L.data() + i, *R = x.R.data() + i;
        for (int k = 0; k < K; ++k) {
            double u = std::fmod(k + pos, (double)K); if (u < 0) u += K;
            const float a1 = (float)((1.0 - wl) * (0.5 - 0.5 * std::cos(2 * kPi * u / K)) + wl * std::exp(-std::pow((u - 4.0) / 0.45, 2.0)));
            const double inc = fL * std::exp2(u) / FS;
            const float a0 = i ? ga[k] : a1, da = (a1 - a0) / (float)kH, f = (float)inc, q = (float)ph[k];
            for (size_t j = 0; j < k1; ++j) {
                const float jf = (float)(int)j, w = q + f * jf, a = a0 + da * jf, v = w + 0.17f;    // 61 degrees apart: wide, no beating in mono
                L[j] += a * (fsin2pi(w) + 0.316f * fsin2pi(2.f * w) + 0.158f * fsin2pi(3.f * w));
                R[j] += a * (fsin2pi(v) + 0.316f * fsin2pi(2.f * v) + 0.158f * fsin2pi(3.f * v));
            }
            ga[k] = a1; ph[k] += inc * kH; ph[k] -= std::floor(ph[k]);
        }
    }
    normalize(x);
    tanhDrive(x, 6.0, 1.0);
    lpN(x, geo3(m.dark, 9000, 6000, 3000), 2);
    const St air = darkAirLayers(c, seed + 77);
    addTo(x, air, dbg(-14) * rms(x.L) / std::max(1e-12, rms(air.L)));
    renderRiser(c, std::move(x), s, out);
}

// ------------------------------------------------------------------ E3 Machine Pump: sample-and-hold noise pumping on the grid
void machinePump(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 44;
    const RiserTime T(m);
    const size_t N = T.n;
    Riser s; s.seed = seed; s.hpLo = 150; s.hpHi = 300; s.hallRt = 2.0;
    const double gam = 1.8 + (m.dark - 0.5), lpEnd = geo3(m.dark, 9000, 6000, 3500);
    St x;
    for (int ch = 0; ch < 2; ++ch) {
        c.check();
        Rng r(seed * 53 + (uint64_t)ch * 101), rs(seed * 59 + (uint64_t)ch * 103);
        Buf b = gaussBuf(r, N);
        envMul(b, [&](double t) { return 0.9 * dbg(-30 + 20 * std::pow(T.u(t), 1.5)); });      // hiss
        double ph = 0;
        float val = 0;
        for (size_t i = 0; i < N; i += kH) {
            const double inc = 1500.0 * std::pow(4.0, std::pow((double)i / (double)N, 1.5)) / FS;   // hold rate 1.5 -> 6 kHz
            for (size_t k = i; k < std::min(N, i + kH); ++k) { ph += inc; if (ph >= 1) { ph -= 1; val = (float)(std::round(rs.uni() * 255.0) / 255.0 * 2.0 - 1.0); } b[k] += val; }
        }
        synth::LadderFilter lf;
        lf.setSampleRate((float)FS); lf.setMode(synth::LadderFilter::LP24); lf.setResonance(0.4f); lf.setDrive(2.0f); lf.setBassComp(0.5f);
        for (size_t i = 0; i < N; i += kH) {
            lf.setCutoff((float)(400.0 * std::pow(lpEnd / 400.0, std::pow((double)i / (double)N, gam))));
            for (size_t k = i; k < std::min(N, i + kH); ++k) b[k] = lf.process(b[k]);
        }
        hpN(b, 150, 4);
        const size_t D = secs(T.beat);              // 1/4-note delay, 40 % feedback, mix 10 -> 25 %
        Buf d(N);
        for (size_t i = D; i < N; ++i) d[i] = b[i - D] + 0.4f * d[i - D];
        envMul(d, [&](double t) { return 0.10 + 0.15 * T.u(t); });
        addTo(b, d);
        (ch ? x.R : x.L) = std::move(b);
    }
    const double depth = m.pump <= 0.5 ? 36.0 * m.pump : 18.0 + 24.0 * (m.pump - 0.5), bpb = m.bpb;
    renderRiser(c, std::move(x), s, out, [=](double t) {     // dips on the beat, on 1/8 in the last bar, on 1/16 in the last beat
        const double left = T.beatsLeft(t), step = left <= 1.0 ? 0.25 : left <= bpb ? 0.5 : 1.0, u = std::fmod(t / T.beat + 1e-9, step) * T.beat, att = 0.003;
        return dbg(-depth * (u < att ? rcos01(u / att) : std::exp(-(u - att) / (0.12 * step * T.beat))));
    });
}

// ------------------------------------------------------------------ F3 Reverse Crash
// Played backwards into the bar. At most 2 bars or 6 s long; before that it is silent, like a real reversed cymbal.
void reverseCrash(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 47;
    const RiserTime T(m);
    Riser s; s.seed = seed; s.hallRt = 1.5; s.hpLo = 150; s.hpHi = 400; s.gainDb = 18; s.gainExp = 1.5; s.lastStageDb = 6;
    const double cl = std::min(std::min(T.sec, 2.0 * m.bpb * T.beat), 6.0);
    St cr = synthCrash(seed, cl + 0.05);
    c.check();
    std::vector<Biquad> q = lpStages(geo3(m.dark, 12500, 8000, 4500), 2);
    q.push_back(Biquad::peak(3400, 0.8, -6.0));             // the fizz
    filt(cr, q);
    const size_t n = std::min(secs(cl), T.n), off = T.n - n;
    cr.resize(n);
    reverseBuf(cr.L); reverseBuf(cr.R);
    fadeIn(cr, 0.03);
    St x(T.n);
    addTo(x, cr, 1.0, off);
    if (off > 0) s.sideExp = std::max(s.sideExp, std::log(0.25) / std::log((double)off / (double)T.n));      // starts narrow where the crash starts
    renderRiser(c, std::move(x), s, out);
}

// ------------------------------------------------------------------ F#3 Snare Roll: 1/16 then 1/32 notes, climbing
// The strokes only shift by 0 .. 5 semitones, 200 of them: read a 4x oversampled source (Hermite) instead of building a sinc
// table for every pitch.
Buf stroke(const Buf& x4, double semis, size_t skip, size_t n) {
    const double inc = 4.0 * std::exp2(semis / 12.0);
    Buf y(n);
    for (size_t i = 0; i < n; ++i) {
        const double p = 4.0 + inc * (double)(i + skip);        // x4 starts with 4 silent samples
        const size_t k = (size_t)p;
        if (k + 2 >= x4.size()) break;
        const float f = (float)(p - (double)k), a = x4[k - 1], b = x4[k], c = x4[k + 1], d = x4[k + 2];
        const float c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2.f * c - 0.5f * d, c3 = 0.5f * (d - a) + 1.5f * (b - c);
        y[i] = ((c3 * f + c2) * f + c1) * f + b;
    }
    return y;
}
void snareRoll(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 45;
    const RiserTime T(m);
    Riser s; s.seed = seed; s.gainDb = 16; s.lastStageDb = 6; s.monotone = false; s.hpHi = 300; s.sendStart = -12; s.sendEnd = -12;
    Rng r(seed);
    St sn = *c.snare;
    sn.resize(std::min(sn.size(), secs(0.6)));
    envMul(sn, [](double t) { return t < 0.45 ? 1.0 : 1.0 - rcos01((t - 0.45) / 0.15); });
    lpN(sn, 17000, 4);                                          // room for the upward shift
    St s4 = resample(sn, 4.0);
    s4.L = delayed(s4.L, 4 / FS); s4.R = delayed(s4.R, 4 / FS);
    St x(T.n + secs(1.0));
    const double half = T.beats / 2;
    std::vector<double> grid;
    for (double b = 0; b < half - 1e-9; b += 0.25) grid.push_back(b);
    for (double b = half; b < T.beats - 1e-9; b += 0.125) grid.push_back(b);
    for (size_t k = 0; k < grid.size(); ++k) {
        if (k % 16 == 0) c.check();
        const double pb = grid[k], t = pb / T.beats, step = pb < half ? 0.25 : 0.125, f0 = 1.5 * step * T.beat, f1 = 3.0 * step * T.beat;
        const double onBeat = std::fabs(pb - std::round(pb)) < 1e-6 ? 1.0 : 0.0;
        const double gDb = -10.0 * (1.0 - std::pow(t, 1.4)) + r.bip() + 1.2 * onBeat, semis = 5.0 * t + r.bip() * 0.10;
        // a new stroke damps the older one: faded from 1.5 to 3 steps after its onset
        const size_t skip = k % 2 ? secs(0.0015) : 0, len = std::min(secs(f1) + 1, (size_t)((double)sn.size() * std::exp2(-semis / 12.0)));
        St h; h.L = stroke(s4.L, semis, skip, len); h.R = stroke(s4.R, semis, skip, len);
        envMul(h, [&](double tt) { return tt < f0 ? 1.0 : 1.0 - rcos01((tt - f0) / (f1 - f0)); });
        // left and right hand: a slight tilt, and every stroke hits a slightly different spot
        filt(h, {Biquad::highShelf(3000, (k % 2 ? 0.8 : -0.8) + 1.0 * r.bip()), Biquad::peak(330.0 * std::exp2(0.5 * r.bip()), 1.2, 2.0 * r.bip())});
        addTo(x, h, dbg(gDb), (size_t)std::llround(pb * T.beat * FS));
    }
    x.resize(T.n + secs(1.0));
    const double lpEnd = geo3(m.dark, 15000, 10000, 5000);
    tvFilter(x, SV_LP, [&](double t) { return 1500.0 * std::pow(lpEnd / 1500.0, std::pow(T.u(t), 1.5 + 0.8 * (m.dark - 0.5))); }, 0.707, 1);
    c.check();
    Buf send = mid(x); hpN(send, 150, 2);
    IrSpec rs; rs.rt100 = 1.1; rs.rt1k = 1.2; rs.rt8k = 0.5; rs.lpHz = 6000; rs.hpHz = 120; rs.coherence = 0.35; rs.attackMs = 1.5; rs.seed = seed + 5;
    const St room = convolve(send, *irFor(rs, &c.cancel), x.size(), &c.cancel);
    addTo(x, room, dbg(-10) * peakAbs(x) / std::max(1e-12, peakAbs(room)));
    renderRiser(c, std::move(x), s, out);
}

constexpr uint32_t kDeps = D_SIZE | D_DARK | D_DIRT | D_TEMPO | D_LENGTH;
const SoundDef kDefs[] = {
    {60, "Dark Air",      "Three drifting bands of dark air; the top opens at the very end.",      S_RISERS, K_RISER, CH_SELF, V_RISE, kDeps | D_KEY, 0, 0, 0, 0, darkAir},
    {61, "Vacuum",        "Sucks everything out and stops just before the bar.",                   S_RISERS, K_RISER, CH_SELF, V_RISE, kDeps | D_KEY, 0, 0, 0, 0, vacuum},
    {62, "Tension",       "Low strings and brass bending up into the key.",                        S_RISERS, K_RISER, CH_SELF, V_RISE, kDeps | D_KEY, 0, 0, 0, 0, tension},
    {63, "Endless",       "Seems to rise forever, then resolves on the key.",                      S_RISERS, K_RISER, CH_SELF, V_RISE, kDeps | D_KEY, 0, 0, 0, 0, endless},
    {64, "Machine Pump",  "Techno machine noise pumping faster and faster. PUMP sets the depth.",  S_RISERS, K_RISER, CH_SELF, V_RISE, kDeps | D_PUMP, 0, 0, 0, 0, machinePump},
    {65, "Reverse Crash", "A long crash played backwards into the bar.",                           S_RISERS, K_RISER, CH_SELF, V_RISE, kDeps, 0, 0, 0, 0, reverseCrash},
    {66, "Snare Roll",    "A snare roll that climbs from 1/16 to 1/32: the metal fill.",           S_RISERS, K_RISER, CH_SELF, V_RISE, kDeps | D_SNARE, 0, 0, 0, 0, snareRoll},
};
} // namespace

// Forward crash. A cymbal is a plate with hundreds of close modes: struck, the low ones speak first, the energy climbs
// into the highs within some 20 ms, and the highs die first. 176 modes carry the metal, three noise bands the wash.
St synthCrash(uint64_t seed, double len) {
    Rng r(seed);
    std::vector<Mode> md;
    for (int i = 0; i < 176; ++i) {
        const double u = (i + r.uni()) / 176.0, f = 260.0 * std::pow(10500.0 / 260.0, std::pow(u, 0.62)), oct = std::log2(f / 1000.0);
        const double t60 = 5.2 / (1.0 + std::pow(f / 4200.0, 1.25)) * (0.7 + 0.6 * r.uni());
        const double a = (0.35 + 0.65 * r.uni()) * std::pow(f / 1000.0, f < 1000 ? 0.55 : 0.15);
        md.push_back({f, a, t60, std::max(0.0015, 0.010 + 0.006 * oct), r.bip() * 0.8, f * (1.0 + 0.0011 * r.bip())});
    }
    St s = modal(md, len, 0.4);
    const double ref = rms(s.L, 0, secs(0.25));
    struct Wash { double hp, lp, tau, db; };
    for (const Wash& w : {Wash{350, 1400, 1.00, -10}, Wash{1400, 4500, 0.62, -5}, Wash{4500, 12000, 0.42, 2}})
        for (Buf* b : {&s.L, &s.R}) {
            Buf n = gaussBuf(r, secs(len));
            filt(n, {Biquad::hp(w.hp), Biquad::lp(w.lp)});
            const double k = dbg(w.db) * ref / std::max(1e-12, rms(n));
            envMul(n, [&](double t) { return k * std::exp(-t / w.tau) * (1.0 - std::exp(-t / 0.004)); });
            addTo(*b, n);
        }
    normalize(s);
    return s;
}
SoundTable riserSounds() { return {kDefs, (int)(sizeof kDefs / sizeof *kDefs)}; }
} // namespace crater
