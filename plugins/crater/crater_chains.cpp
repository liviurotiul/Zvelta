#include "crater_chains.h"

namespace crater {

// ================================================================== bomb chain
namespace {
double envTail(const Bomb& b, double t) {
    double a = t > b.tailKnee ? dbg(-b.tailExtraDbS * (t - b.tailKnee)) : 1.0;
    if (b.gateSec > 0 && t > b.gateSec) a *= 1.0 - rcos01((t - b.gateSec) / (b.gateRelMs * 1e-3));
    return a;
}
// How long the tail can matter: until hall level + decay reach -96 dB (the file is trimmed at -84)
double tailSec(const Bomb& b, double rt) {
    const double t = (96.0 + b.hallDb + b.tailExtraDbS * b.tailKnee) / (60.0 / rt + b.tailExtraDbS);
    return std::max(1.0, b.gateSec > 0 ? std::min(t, b.gateSec + 0.3) : t);
}
struct Front { St dry; std::vector<double> modes; };
Front bombFront(const RenderCtx& c, const St& src, const Bomb& b) {
    const Macros& m = c.m;
    Front f;
    St& dry = f.dry;
    dry = src;
    dry.resize(src.size() + secs(0.05));
    if (b.preDriveDb > 0) {
        const double gd = dbg(b.preDriveDb * (0.4 + 1.2 * m.dirt));
        const float g = (float)gd, k = (float)(1.0 / std::tanh(gd));
        shape4x(dry, [g, k](float x) { return k * ftanh(g * x); });
    }
    normalize(dry);
    if (b.stickDb > -60) {
        const St& ss = b.stickSrc ? *b.stickSrc : src;
        St st = ss;
        st.resize(std::min(st.size(), secs(0.035)));
        hpN(st, 1500, 4);
        envMulX(st, [](double t) { return t < 0.02 ? 1.0 : 1.0 - rcos01((t - 0.02) / 0.012); });
        addTo(dry, st, dbg(b.stickDb + c.crackDb()) / std::max(1e-9, peakAbs(ss)));
        normalize(dry);
    }
    // ring control: after the attack the source's modes are notched and its ring low-passed
    if (b.notches > 0) f.modes = tonalPeaks(mid(dry), 120.0, 800.0, b.notches);
    {
        std::vector<Biquad> q;
        for (double fr : f.modes) q.push_back(Biquad::peak(fr, 6.0, b.ringNotchDb));
        q.push_back(Biquad::lp(b.ringLp));
        St dk = dry;
        filt(dk, q);
        const auto x = [](double t) { return rcos01((t - 0.06) / 0.10); };
        envMul(dk, x);
        envMul(dry, [&](double t) { return 1.0 - x(t); });
        addTo(dry, dk);
    }
    if (b.preRoom) b.preRoom(dry);
    return f;
}
St bombRoom(const RenderCtx& c, const Front& f, const Bomb& b) {
    Buf send = mid(f.dry);
    std::vector<Biquad> q = hpStages(150, 2);
    for (double fr : f.modes) q.push_back(Biquad::peak(fr, 6.0, b.roomNotchDb));
    filt(send, q);
    IrSpec s;
    const double rr = b.roomRt * (c.m.size < 0.5 ? 0.6 + 0.8 * c.m.size : 1.0 + (c.m.size - 0.5));   // 0.6 .. 1.5 s
    s.rt100 = rr * 0.9; s.rt1k = rr; s.rt8k = rr * 0.4; s.lpHz = b.roomLp; s.hpHz = 120; s.coherence = 0.45;
    s.attackMs = 1.0; s.modDb = 3; s.modHz = 1.2; s.seed = b.seed * 5 + 1; s.regular = true;
    St room = convolve(send, *irFor(s, &c.cancel), 0, &c.cancel);
    scale(room, dbg(b.roomDb) / std::max(1e-9, peakAbs(room)));
    return room;
}
// Extra layers on the dry bus: they join the dry part, then everything is brought back to a bus peak of 1
void addLayers(const Bomb& b, St& bus, St& dry, St& room) {
    St e(bus.size());
    b.postRoom(e);
    addTo(bus, e);
    addTo(dry, e);
    const double g = 1.0 / std::max(1e-12, peakAbs(bus));
    scale(bus, g); scale(dry, g); scale(room, g);
}
Buf hallSend(const St& bus, const Bomb& b) { Buf s = mid(bus); hpN(s, b.sendHp, b.sendHpOrder); return delayed(s, b.hallPreMs * 1e-3); }
// Static bells that take the third-octave bumps of x (0.3-2 s, 100-2500 Hz) down to maxDb above their neighbours.
std::vector<Biquad> flattenBands(const St& x, double maxDb) {
    const size_t N = 16384, a = secs(0.3), e = std::min(x.size(), secs(2.0));
    std::vector<double> P(N / 2, 0.0);
    Buf re(N), im(N), wa(N), wb(N);
    int frames = 0;
    for (size_t p = a; p + N <= e; p += N / 2, ++frames) {      // two real channels as one complex frame: |L|^2 + |R|^2
        for (size_t i = 0; i < N; ++i) { const float w = (float)(0.5 - 0.5 * std::cos(2 * kPi * (double)i / N)); re[i] = w * x.L[p + i]; im[i] = w * x.R[p + i]; }
        fft(fftPlan(N), re.data(), im.data(), wa.data(), wb.data());
        for (size_t k = 1; k < N / 2; ++k) P[k] += re[k] * (double)re[k] + im[k] * (double)im[k] + re[N - k] * (double)re[N - k] + im[N - k] * (double)im[N - k];
    }
    std::vector<Biquad> q;
    if (!frames) return q;
    const int B = 29, G = 2;                                    // sixth-octave steps from 80 Hz, third-octave wide
    const auto fc = [](int i) { return 79.37 * std::exp2(i / 6.0); };
    for (int it = 0; it < 7; ++it) {
        double L[B], best = maxDb; int at = -1;
        for (int i = 0; i < B; ++i) {
            double s = 0;
            const size_t k0 = (size_t)std::ceil(fc(i) * std::exp2(-1.0 / 6) * N / FS), k1 = (size_t)(fc(i) * std::exp2(1.0 / 6) * N / FS);
            for (size_t k = k0; k <= k1; ++k) s += P[k];
            L[i] = 10 * std::log10(s + 1e-30);
        }
        for (int i = G; i < B - G; ++i) { const double d = L[i] - 0.5 * (L[i - G] + L[i + G]); if (d > best) { best = d; at = i; } }
        if (at < 0) break;
        const Biquad b = Biquad::peak(fc(at), 2.5, -std::min(9.0, best - 0.6 * maxDb));
        q.push_back(b);
        for (size_t k = 1; k < N / 2; ++k) {
            const double w = 2 * kPi * (double)k / N, c1 = std::cos(w), c2 = std::cos(2 * w), s1 = std::sin(w), s2 = std::sin(2 * w);
            const double nr = b.b0 + b.b1 * c1 + b.b2 * c2, ni = b.b1 * s1 + b.b2 * s2, dr = 1 + b.a1 * c1 + b.a2 * c2, di = b.a1 * s1 + b.a2 * s2;
            P[k] *= (nr * nr + ni * ni) / (dr * dr + di * di);
        }
    }
    return q;
}
St bombHallReturn(const RenderCtx& c, const Buf& send, const Bomb& b) {
    const Macros& m = c.m;
    IrSpec s;
    s.rt1k = std::min(10.0, b.hallRt * sizeMul(m)); s.rt100 = s.rt1k * b.hallLowMul; s.rt8k = s.rt1k * b.hallHiMul;
    s.lpHz = 11000; s.hpHz = 60; s.coherence = b.hallCoh; s.attackMs = b.hallAttMs; s.modDb = b.hallModDb; s.modHz = 0.6; s.seed = b.seed * 5 + 2; s.regular = true;
    const double rtMax = std::max(s.rt100, s.rt1k), need = tailSec(b, rtMax);
    const double nominal = b.gateSec > 0 ? std::min(rtMax * 1.6, b.gateSec + 0.3) : std::min(rtMax * 1.6, 9.0);
    s.lenSec = std::min(nominal, std::ceil(need * 2.0) / 2.0);   // 0.5 s steps: small changes reuse the cached IR
    if (b.erDb > -60) { s.er = 16; s.erDb = b.erDb; s.erSeed = b.seed * 5 + 3; }
    const auto ir = irFor(s, &c.cancel);
    const size_t maxN = secs(need);
    St hall = convolve(send, *ir, maxN, &c.cancel);
    if (b.octDb > -60) {   // octave-down cave: the first part of the send an octave lower into the same hall, a darker second space
        const size_t nf = secs(b.octSendSec);
        Buf s2 = resample(send, 2.0, nf);
        const double f = b.octSendSec;
        envMul(s2, [f](double t) { return 1.0 - rcos01(t / f); });
        St oc = convolve(s2, *ir, maxN, &c.cancel);
        envMul(oc, [&](double t) { return rcos01((t - b.octIn0) / (b.octIn1 - b.octIn0)); });
        oc.resize(std::min(oc.size(), hall.size()));
        addTo(hall, oc, dbg(b.octDb) * peakAbs(hall) / std::max(1e-12, peakAbs(oc)));
    }
    // tail low-pass, bright -> dark over lpTime
    const double lpS = b.lpStart > 0 ? b.lpStart * geo3(m.dark, 1.5, 1.0, 0.62) : geo3(m.dark, 12000, 8000, 5000);
    const double lpE = b.lpEnd > 0 ? b.lpEnd * geo3(m.dark, 1.6, 1.0, 0.6) : geo3(m.dark, 3500, 2200, 1300);
    const double tau = b.lpTime / 3.0, lr = std::log(lpS / lpE);
    tvFilter(hall, SV_LP, [&](double t) { return lpE * std::exp(lr * std::exp(-t / tau)); }, 0.707, 1);
    // what actually rings in this hall is notched on the return, then a broad cut at 700 Hz
    std::vector<Biquad> q;
    if (b.hallNotches > 0) for (double f : tailResonances(hall, 0.5, 2.0, b.notchLo, b.notchHi, b.hallNotches)) q.push_back(Biquad::peak(f, 7.0, b.notchDb));
    if (b.hall700Db != 0) q.push_back(Biquad::peak(700, 0.8, b.hall700Db));
    filt(hall, q);
    if (b.hallFlatDb > 0) filt(hall, flattenBands(hall, b.hallFlatDb));
    scale(hall, dbg(b.hallDb) / std::max(1e-9, peakAbs(hall)));
    if (b.driftDb > 0) tailDrift(hall, b.driftDb, b.driftHz, b.seed, send.size() + irSamples(nominal) - 1);
    return hall;
}
} // namespace

St bombHall(const RenderCtx& c, const St& src, const Bomb& b) {
    Front f = bombFront(c, src, b);
    St room = bombRoom(c, f, b), bus = f.dry;
    addTo(bus, room);
    if (b.postRoom) addLayers(b, bus, f.dry, room);
    St hall = bombHallReturn(c, hallSend(bus, b), b);
    envMul(hall, [&](double t) { return envTail(b, t); });
    monoBelow(hall, b.monoHz);
    return hall;
}

void renderBomb(const RenderCtx& c, const St& src, const Bomb& b, RenderOut& out) {
    const Macros& m = c.m;
    Front f = bombFront(c, src, b);
    c.check();
    St wet = bombRoom(c, f, b), bus = f.dry;
    addTo(bus, wet);
    if (b.postRoom) addLayers(b, bus, f.dry, wet);
    St dry = std::move(f.dry);
    c.check();
    const Buf send = hallSend(bus, b);
    St hall = bombHallReturn(c, send, b);
    c.check();
    if (b.airDb > -60) {    // the send through a short bright space, so the wires still read in the first half second
        IrSpec s; s.rt100 = b.airRt; s.rt1k = b.airRt; s.rt8k = b.airRt * 0.8; s.lpHz = 14000; s.hpHz = 2000;
        s.coherence = 0.1; s.attackMs = 30; s.modDb = 0; s.modHz = 0.7; s.seed = b.seed * 5 + 4; s.regular = true;
        St air = convolve(send, *irFor(s, &c.cancel), 0, &c.cancel);
        hpN(air, 4000, 4);
        air.resize(std::min(air.size(), hall.size()));
        addTo(hall, air, dbg(b.hallDb + b.airDb) / std::max(1e-12, peakAbs(air)));
    }
    if (b.hallGain) envMul(hall, b.hallGain);
    addTo(wet, hall);
    // tail shape, designed gate, attack envelope
    const double k = dbg(b.attackBoostDb) - 1.0;
    const auto shape = [&](double t) { return envTail(b, t) * (1.0 + k * (1.0 - rcos01((t - 0.020) / 0.025))); };
    envMul(dry, shape); envMul(wet, shape);
    St full(std::max(dry.size(), wet.size()));
    addTo(full, dry); addTo(full, wet);
    trimTail(full, -96.0, 5.0);
    dry.resize(std::min(dry.size(), full.size()));
    c.check();
    // Post chain: band-split drive, snap, soft clip, EQ. It is not linear, so the dry part runs through the same chain
    // with the full signal's reference levels, and wet = full - dry: SPACE at 0 dB gives exactly the designed sound.
    double refM[2], refH[2], refC = 0;
    const double dMid = b.midDriveDb * (0.4 + 1.2 * m.dirt), dHi = b.hiDriveDb * (0.4 + 1.2 * m.dirt), kSnap = dbg(b.snapDb) - 1.0;
    std::vector<Biquad> eq;
    if (b.eq300 != 0) eq.push_back(Biquad::peak(300, 2.0, b.eq300));
    if (b.eq3k2 != 0) eq.push_back(Biquad::peak(3200, 3.0, b.eq3k2));
    if (b.hp40) eq.push_back(Biquad::hp(40));
    auto post = [&](St& x, bool first) {
        St lo, rest, mi, hi;
        lr4Split(x, 110, lo, rest); lr4Split(rest, 2500, mi, hi);
        for (int ch = 0; ch < 2; ++ch) {            // each channel is driven against its own peak
            Buf &M = ch ? mi.R : mi.L, &H = ch ? hi.R : hi.L;
            if (first) { refM[ch] = std::max(peakAbs(M), 1e-9); refH[ch] = std::max(peakAbs(H), 1e-9); }
            tanhDrive(M, dMid, refM[ch]);
            tanhDrive(H, dHi, refH[ch]); scale(H, 0.8);
        }
        x = std::move(lo); addTo(x, mi); addTo(x, hi);
        if (b.snapDb > 0) {
            St hf; const size_t n = std::min(x.size(), secs(0.041));
            hf.L = Buf::raw(n); hf.R = Buf::raw(n);
            std::copy(x.L.begin(), x.L.begin() + n, hf.L.begin()); std::copy(x.R.begin(), x.R.begin() + n, hf.R.begin());
            hpN(hf, 2000, 4);
            envMulX(hf, [kSnap](double t) { return kSnap * (1.0 - rcos01((t - 0.02) / 0.02)); });
            addTo(x, hf);
        }
        if (first) refC = std::max(peakAbs(x), 1e-12);
        tanhDrive(x, b.clipDb * (0.5 + m.dirt), refC);
        filt(x, eq);
        monoBelow(x, b.monoHz);
    };
    post(full, true);
    c.check();
    post(dry, false);
    out.wet = std::move(full);
    addTo(out.wet, dry, -1.0);
    out.dry = std::move(dry);
}

// ================================================================== DIRT above 50
void grit(RenderOut& o, double amount, bool tonal, const Cancel& cancel) {
    if (amount <= 0) return;
    const float g = (float)((tonal ? 6.5 : 3.5) * amount);
    float c = 0;                                                // the bend of the curve, re the peak of the whole sound
    const auto fuzz = [&](St x) {
        std::vector<Biquad> in = hpStages(350, 4), out = hpStages(1500, 4);
        in.push_back(Biquad::lp(4000));
        out.push_back(Biquad::lp(8500)); out.push_back(Biquad::lp(8500));
        filt(x, in);
        if (c == 0) c = (tonal ? 1.2f : 0.4f) * (float)peakAbs(x) + 1e-10f;
        const float c0 = c;
        shape4x(x, [g, c0](float v) { const float q = v * v; return g * c0 * q / (q + c0 * c0); });
        filt(x, out);
        return x;
    };
    St full = o.dry;                                            // wet = full - dry again, as in the bomb chain
    full.resize(std::max(o.dry.size(), o.wet.size()));
    addTo(full, o.wet);
    St f = fuzz(std::move(full));
    cancel.check();
    St d = fuzz(o.dry);
    addTo(f, d, -1.0);
    o.wet.resize(f.size());
    addTo(o.wet, f);
    addTo(o.dry, d);
}

// ================================================================== riser chain
double riserSize(const Macros& m) { return sizeMul(m); }
std::function<double(double)> gridGesture(const RiserTime& rt, double bpb, double gapBeats, double depth0, double depth1) {
    return [=](double t) {
        const double bl = rt.beatsLeft(t) - gapBeats, span = 2.0 * bpb;
        if (bl > span || bl <= 0) return 1.0;
        const double step = bl > 3.0 ? 1.0 : (bl > 1.0 ? 0.5 : 0.25), ph = std::fmod(t / rt.beat, step) / step;
        return dbg(-(depth0 + (depth1 - depth0) * (1.0 - bl / span)) * (0.5 - 0.5 * std::cos(2 * kPi * ph)));
    };
}
namespace {
double riserGainDb(const Riser& s, double beatsLeft, double beats) {
    if (beatsLeft <= 1.0) return -s.lastStageDb * (1.0 - std::pow(1.0 - beatsLeft, 1.5));   // steepest at the land
    const double u = clamp01((beats - beatsLeft) / std::max(1e-9, beats - 1.0));
    return -s.gainDb + (s.gainDb - s.lastStageDb) * std::pow(u, s.gainExp);
}
St sumTo(const St& a, const St& b, size_t n) {
    St s; s.L = Buf::raw(n); s.R = Buf::raw(n);
    for (size_t i = 0; i < n; ++i) { s.L[i] = a.L[i] + b.L[i]; s.R[i] = a.R[i] + b.R[i]; }
    return s;
}
void sideGain(St& x, const Curve& g, size_t N) {       // width curve; after the land its last value holds
    for (size_t j = 0, i = 0; i < x.size(); ++j, i += g.hop) {
        const size_t last = N / g.hop;
        const float a = g.v[std::min(j, last)], b = g.v[std::min(j + 1, last)], d = (b - a) / (float)g.hop;
        const size_t n = std::min(g.hop, x.size() - i);
        float *l = x.L.data() + i, *r = x.R.data() + i;
        for (size_t k = 0; k < n; ++k) { const float m = 0.5f * (l[k] + r[k]), s = 0.5f * (l[k] - r[k]) * (a + d * (float)(int)k); l[k] = m + s; r[k] = m - s; }
    }
}
} // namespace

void renderRiser(const RenderCtx& c, St dry, const Riser& s, RenderOut& out, const std::function<double(double)>& mod, const Buf* sub) {
    const Macros& m = c.m;
    const RiserTime T(m);
    const size_t N = T.n;
    dry.resize(N);
    normalize(dry);
    {   // saturation: DIRT-scaled, strongest early, 0 at the peak
        const double gd = dbg(4 + 12 * m.dirt);
        const float g = (float)gd, k = (float)(1.0 / std::tanh(gd)), mx0 = (float)(s.satMix * 2.0 * m.dirt), inv = 1.f / (float)N;
        for (Buf* p : {&dry.L, &dry.R}) { float* x = p->data(); for (size_t i = 0; i < N; ++i) { const float mx = mx0 * (1.f - (float)(int)i * inv); x[i] = (1.f - mx) * x[i] + mx * k * ftanh(g * x[i]); } }
    }
    tvFilter(dry, SV_HP, [&](double tt) { const double t = tt / T.sec; return t < 0.75 ? s.hpLo : s.hpLo * std::pow(s.hpHi / s.hpLo, std::pow((t - 0.75) / 0.25, 1.5)); }, 0.707, 2);
    if (s.flatten) {        // the riser curve alone sets the level (detector with the K-weighting shelf)
        St det = dry;
        filt(det, Biquad::highShelf(1500, 4.0));
        Curve e = rmsCurve(det, N, std::max(0.03, 0.125 * T.beat));
        float ref = 0;
        for (float v : e.v) ref = std::max(ref, v + 1e-12f);
        for (float& v : e.v) v = std::min(10.f, std::max(0.1f, ref / (v + 1e-12f)));
        e.apply(dry);
    }
    const size_t G = std::min(N - 1, (size_t)std::llround(s.gapBeats * T.beat * FS)), Np = N - G;
    envMul(dry, [&](double t) { return dbg(riserGainDb(s, std::max(0.0, T.beatsLeft(t) - s.gapBeats), T.beats - s.gapBeats)); });
    for (size_t i = Np; i < N; ++i) dry.L[i] = dry.R[i] = 0;
    c.check();
    St wet;
    {   // hall: the send falls while the riser arrives (drier as it gets close); the hangover follows SIZE
        Buf send = mid(dry);
        envMul(send, [&](double t) { return dbg(s.sendStart + (s.sendEnd - s.sendStart) * T.u(t)); });
        hpN(send, s.hallHp, 2);
        const double rt = s.hallRt * riserSize(m);
        IrSpec h; h.rt100 = rt; h.rt1k = rt; h.rt8k = rt * 0.4; h.lpHz = s.hallLp; h.hpHz = 100; h.coherence = 0.25;
        h.attackMs = 10; h.modDb = 4; h.modHz = 0.5; h.seed = s.seed * 7 + 3; h.lenSec = rt * 1.5;
        wet = convolve(send, *irFor(h, &c.cancel), 0, &c.cancel);
    }
    c.check();
    {   // width: S/M of dry + wet follows sideStart -> sideEnd (200 ms RMS, side gain at most +9 dB)
        const St sum = sumTo(dry, wet, N);
        St M(N), S(N);
        for (size_t i = 0; i < N; ++i) { M.L[i] = 0.5f * (sum.L[i] + sum.R[i]); S.L[i] = 0.5f * (sum.L[i] - sum.R[i]); }
        const Curve cm = rmsCurve(M, N, 0.1), cs = rmsCurve(S, N, 0.1);
        Curve g(N, cm.hop);
        for (size_t j = 0; j < g.v.size(); ++j) {
            const double tgt = s.sideStart + (s.sideEnd - s.sideStart) * std::pow(clamp01((double)(j * g.hop) / (double)N), s.sideExp);
            g.v[j] = (float)std::min(dbg(9), dbg(tgt) * (cm.v[j] + 1e-12) / (cs.v[j] + 1e-12));
        }
        onePole(g, 0.05);
        sideGain(dry, g, N); sideGain(wet, g, N);
    }
    if (s.monotone && Np > 4 * secs(s.monoWin)) {   // the level never falls on the way up (suffix minimum of the 50 ms RMS)
        Curve e = rmsCurve(sumTo(dry, wet, Np), Np, s.monoWin);
        Curve g(wet.size(), e.hop);
        float sm = 1e30f;
        const size_t last = Np / e.hop;
        for (size_t j = last + 1; j-- > 0;) { sm = std::min(sm, e.v[j] + 1e-12f); g.v[j] = sm / (e.v[j] + 1e-12f); }
        for (size_t j = last + 1; j < g.v.size(); ++j) g.v[j] = 1.f;
        onePole(g, 0.02);
        for (size_t j = last + 1; j < g.v.size(); ++j) g.v[j] = g.v[last];
        g.apply(dry); g.apply(wet);
    }
    if (mod) {
        St tail = sliceFrom(wet, N);
        wet.resize(N);
        if (!s.modIsFilter) {
            const double end = mod((double)(N - 1) / FS);
            envMul(dry, mod); envMul(wet, mod);
            envMul(tail, [end](double t) { return end + (1.0 - end) * rcos01(t / 0.05); });
        } else {            // the grid gesture as a 12 dB/oct low-pass dip whose floor rises with the build (no gain riding)
            const auto fc = [&](double t) {
                const double g = mod(t), u = T.u(t);
                return std::max(s.dipFloor * std::pow(s.dipRise, u), 14000.0 * std::exp2(-0.4 * std::max(0.0, -todb(g))));
            };
            tvFilter(dry, SV_LP, fc, 0.707, 1);
            tvFilter(wet, SV_LP, fc, 0.707, 1);
        }
        addTo(wet, tail, 1.0, N);
    }
    if (s.minSlopeDb > 0) { // every beat at least minSlopeDb louder than the one before (K-weighted), earlier beats give way
        const size_t Bs = (size_t)(T.beat * FS), nb = Np / Bs;
        if (nb >= 3) {
            St k = sumTo(dry, wet, Np);
            kWeight(k);
            std::vector<double> d(nb), ctr(nb);
            double tgt = 0;
            for (size_t j = 0; j < nb; ++j) {       // j = 0 is the last beat
                const size_t a = Np - (j + 1) * Bs;
                const double L = 10 * std::log10(std::max((energy(k.L.data() + a, Bs) + energy(k.R.data() + a, Bs)) / (double)Bs, 1e-30));
                tgt = j == 0 ? L : std::min(L, tgt - s.minSlopeDb);
                d[j] = tgt - L; ctr[j] = (double)a + 0.5 * (double)Bs;
            }
            const auto gAt = [&](double t) {
                const double i = t * FS;
                if (i >= ctr[0]) return 1.0;
                if (i <= ctr[nb - 1]) return dbg(d[nb - 1]);
                const size_t j = std::min(nb - 2, (size_t)((ctr[0] - i) / (double)Bs));
                const double u = (ctr[j] - i) / (ctr[j] - ctr[j + 1]);
                return dbg((1 - u) * d[j] + u * d[j + 1]);
            };
            envMul(dry, gAt); envMul(wet, gAt);
        }
    }
    c.check();
    if (s.closeBeats > 0) { // Vacuum: the low-pass closes before the stop
        const double t1 = Np / FS, t0 = t1 - s.closeBeats * T.beat;
        const auto fc = [&](double t) { return t <= t0 ? 20000.0 : 8000.0 * std::pow(300.0 / 8000.0, std::pow(clamp01((t - t0) / (t1 - t0)), 0.7)); };
        tvFilter(dry, SV_LP, fc, 0.9, 2); tvFilter(wet, SV_LP, fc, 0.9, 2);
    }
    if (sub && m.sub) { Buf sb = *sub; sb.resize(std::min(sb.size(), N)); addTo(dry, sb, peakAbs(dry) * dbg(s.subDb)); }
    // mono lows on each part first, then the stop: the zero-phase filter must not smear anything past the land
    monoBelow(dry, 250); monoBelow(wet, 250);
    if (G == 0 && wet.size() > N) {
        if (s.hangHp > 0 || s.hangLp > 0) {
            St wf = wet;
            if (s.hangHp > 0) hpN(wf, s.hangHp, 2);
            if (s.hangLp > 0) lpN(wf, s.hangLp, 2);
            const double t0 = (double)N / FS;
            envMul(wet, [t0](double t) { return 1.0 - clamp01((t - t0) / 0.05); });
            envMul(wf, [t0](double t) { return clamp01((t - t0) / 0.05); });
            addTo(wet, wf);
        }
        const double extra = s.hangRt > 0 ? 60.0 / s.hangRt - 60.0 / (s.hallRt * riserSize(m)) : 0.0;
        if (extra > 0) envMul(wet, [&](double t) { return t <= T.sec ? 1.0 : dbg(-extra * (t - T.sec)); });
    }
    fadeOutAt(dry, Np, s.stopMs * 1e-3);
    if (G > 0) { fadeOutAt(wet, Np, s.stopMs * 1e-3); dry.resize(Np); wet.resize(Np); }
    out.dry = std::move(dry); out.wet = std::move(wet);
    out.land = N; out.stop = Np;
}

// ================================================================== swells
St fromPeak(const St& wet, double skip, double minSkip, double searchTo) {
    const size_t w = secs(0.02), end = std::min(wet.size(), secs(searchTo));
    size_t at = secs(minSkip);
    double best = -1;
    for (size_t a = at; a + w < end; a += w / 4) {
        const double e = energy(wet.L.data() + a, w) + energy(wet.R.data() + a, w);
        if (e > best) { best = e; at = a; }
    }
    return sliceFrom(wet, at + secs(skip));
}

} // namespace crater
