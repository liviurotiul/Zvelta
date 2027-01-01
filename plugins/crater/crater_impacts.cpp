// CRATER section C2: IMPACTS.
#include "crater_sources.h"

namespace crater {
namespace {

// DARK beyond the hall's own low-pass: a shelf on a tail (or an attack), flat at 0.5.
template <class X> void darkShelf(X& x, const Macros& m, double hz, double rangeDb) {
    if (m.dark != 0.5) filt(x, Biquad::highShelf(hz, -rangeDb * (m.dark - 0.5), 0.6));
}

// C2 Deep Boom: sub + phase-locked octave body + thump + crack, a dark hall for the low layers and a short stereo hall
// for the crack. A mono sub boom.
void boomParts(const RenderCtx& c, uint64_t seed, Buf& dry, St& hall, double dirt = 0.5) {
    const Macros& m = c.m;
    Rng r(seed);
    const double fk = keyIn(m, 32.0, 64.0), len = 4.0;                                           // D1 36.7 Hz
    const auto relAt = [](double t) { return t < 2.5 ? 1.0 : 1.0 - rcos01((t - 2.5) / 1.2); };    // the sub's release
    const size_t n = secs(len);
    Buf sub(n), bd(n), th = Buf::raw(secs(0.3)), ck;
    {
        double ph = 0, e = 7.0 / 12.0; const double ke = std::exp(-1.0 / (0.035 * FS));
        for (size_t i = 0; i < n; ++i) {
            ph += fk * (double)fexp2((float)e) / FS; ph -= std::floor(ph); e *= ke;
            sub[i] = fsin2pi((float)ph); bd[i] = fsin2pi((float)(2.0 * ph));                      // the body is locked to the sub
        }
        if (!m.sub) scale(sub, 0.0);
        envMulX(sub, [](double t) { return rcos01(t / 0.006); }, 0.006);
        envMulX(bd, [](double t) { return rcos01(t / 0.004); }, 0.004);
        // a slow sag, so the envelope peaks on the hit and not somewhere on a flat hold
        envMul(sub, [&](double t) { return dbg(-2.2 * (1.0 - std::exp(-t / 0.22))) * (t < 0.8 ? 1.0 : std::exp(-6.9078 * (t - 0.8) / 4.8)) * relAt(t); });
        envMul(bd, [&](double t) { return std::exp(-t / 1.6) * relAt(t); });
        tanhDrive(bd, 4.0, 1.0);
    }
    {   // thump: a 40 ms burst at 200-500 Hz with its own seed
        Rng rt(0x7457u + seed);
        fillGauss(rt, th.data(), th.size());
        envMulX(th, [](double t) { return rcos01(t / 0.002) * std::exp(-t / 0.04); });
        hpN(th, 200, 4); lpN(th, 500, 4); normalize(th);
    }
    ck = gaussBuf(r, secs(0.08));   // 20 ms of noise at 1-9 kHz: top end without a needle peak
    envMulX(ck, [](double t) { return rcos01(t / 0.0005) * std::exp(-t / 0.02); });
    hpN(ck, 1000, 2); lpN(ck, 9000, 2); normalize(ck);
    dry = Buf(n);
    addTo(dry, sub, dbg(-1)); addTo(dry, bd, dbg(-1.5)); addTo(dry, th, dbg(-6)); addTo(dry, ck, dbg(0));
    {   // harmonics: sub + body driven hard, only 220 Hz - 3 kHz kept, so the boom reads on small speakers (DIRT)
        Buf hv(n), ref(n);
        addTo(hv, sub, 0.6); addTo(hv, bd, 0.5);
        const float g = (float)dbg(14 + 12 * (dirt - 0.5));
        for (size_t i = 0; i < n; ++i) hv[i] = ftanh(g * hv[i]);
        std::vector<Biquad> q = hpStages(220, 4); q.push_back(Biquad::lp(3000));
        filt(hv, q);
        addTo(ref, sub, dbg(-1)); addTo(ref, bd, dbg(-1.5));
        addTo(dry, hv, dbg(-11 + 12 * (dirt - 0.5)) * rms(ref, secs(0.3), secs(2.0)) / std::max(1e-12, rms(hv, secs(0.3), secs(2.0))));
    }
    {   // the crack may stick out at most 1 dB over the boom's own peak, then a gentle tanh over everything
        Buf rest(n); std::copy(dry.begin() + secs(0.04), dry.end(), rest.begin());
        const double pkB = peakAbs(rest);
        const float t0 = (float)(pkB * dbg(1.0) * 0.8), kn = (float)(pkB * dbg(1.0) * 0.2), ik = 1.f / kn;
        shape4x(dry, [t0, kn, ik](float v) { const float a = std::fabs(v), o = a - t0, y = o <= 0.f ? a : t0 + kn * ftanh(o * ik); return v < 0.f ? -y : y; }, 0, secs(0.12));
        tanhDrive(dry, 5.0, std::max(1e-12, peakAbs(dry)));
    }
    hpN(dry, 25, 2); normalize(dry);
    c.check();
    Buf send = dry; hpN(send, 150, 4); send = delayed(send, 0.010);
    IrSpec h; h.rt1k = 7.0 * sizeMul(m); h.rt100 = 8.0 * sizeMul(m); h.rt8k = 1.5; h.lpHz = 2000; h.hpHz = 60;
    h.coherence = 0.55; h.attackMs = 20; h.modDb = 1; h.modHz = 0.5; h.seed = seed + 2; h.lenSec = 9.0; h.regular = true;
    hall = convolve(send, *irFor(h, &c.cancel), secs(9.6), &c.cancel);
    lpN(hall, 2000 * std::exp2((0.5 - m.dark) * 1.5), 2);
    scale(hall, dbg(-13) / std::max(1e-12, peakAbs(hall)));
    tailDrift(hall, 1.75, 0.25, seed, send.size() + irSamples(9.0) - 1);
    {   // the sub's release also releases the hall below 150 Hz
        St lo, hi; lr4Split(hall, 150, lo, hi);
        envMul(lo, [&](double t) { return relAt(t) + (1 - relAt(t)) * dbg(-12); });
        hall = std::move(lo); addTo(hall, hi);
    }
    c.check();
    {   // short stereo hall from the crack and thump only
        Buf bs(secs(0.4)); addTo(bs, ck, dbg(c.crackDb())); addTo(bs, th);
        IrSpec b; b.rt100 = 2.2 * sizeMul(m); b.rt1k = 3.0 * sizeMul(m); b.rt8k = 0.9; b.lpHz = 3500; b.hpHz = 250;
        b.coherence = 0.3; b.attackMs = 6; b.modDb = 3; b.modHz = 0.6; b.seed = seed + 5;
        St br = convolve(delayed(bs, 0.006), *irFor(b, &c.cancel), secs(9.6), &c.cancel);
        addTo(hall, br, dbg(-5) / std::max(1e-12, peakAbs(br)));
    }
    darkShelf(hall, m, 700, 18); darkShelf(dry, m, 1500, 9);
    monoBelow(hall, 250);
}
void deepBoom(const RenderCtx& c, RenderOut& out) {
    Buf dry;
    boomParts(c, 31, dry, out.wet, c.m.dirt);
    out.dry = dual(dry);
}


// ------------------------------------------------------------------ helpers
// One static soft clip over dry + wet, split again so that SPACE can still scale the wet part: dry is clipped alone
// against the same reference, wet is the rest.
void clipBoth(RenderOut& o, double driveDb, double monoHz) {
    St full = o.wet;
    addTo(full, o.dry);
    o.dry.resize(full.size());
    const double ref = std::max(peakAbs(full), 1e-12);
    if (driveDb > 0) { tanhDrive(full, driveDb, ref); tanhDrive(o.dry, driveDb, ref); }
    monoBelow(full, monoHz); monoBelow(o.dry, monoHz);
    addTo(full, o.dry, -1.0);
    o.wet = std::move(full);
}
// Modes whose pitch falls together after the strike, like a drum head or a sheet hit hard: every mode starts
// `bend * dropSt` semitones sharp and settles with time constant `tau`.
struct Swept { double f, amp, t60, pan = 0.0, bend = 1.0, attack = 0.0005; };
St sweptModal(const std::vector<Swept>& modes, double dropSt, double tau, double len, Rng& r) {
    constexpr size_t H = 16;
    const size_t n = secs(len);
    St out(n);
    std::vector<float> bend(n / H + 2);
    for (size_t j = 0; j < bend.size(); ++j) bend[j] = (float)std::exp(-((double)j + 0.5) * H / FS / tau);
    for (const Swept& m : modes) {
        const size_t end = std::min(n, secs(m.t60 * 1.5 + 0.02));                 // -90 dB
        const float gl = (float)(m.amp * std::sqrt(0.5 * (1 - m.pan))), gr = (float)(m.amp * std::sqrt(0.5 * (1 + m.pan)));
        const double kd = std::exp(-6.9078 * H / (m.t60 * FS)), ka = std::exp(-(double)H / (m.attack * FS));
        double ph = 0.05 * r.uni(), d = 1.0, a = 1.0, e0 = 0.0;
        for (size_t i = 0, j = 0; i < end; i += H, ++j) {
            const double inc = m.f * (double)fexp2((float)(dropSt * m.bend / 12.0) * bend[j]) / FS;
            d *= kd; a *= ka;
            const double e1 = d * (1.0 - a);
            const float p0 = (float)ph, di = (float)inc, g0 = (float)e0, dg = (float)((e1 - e0) / H);
            const size_t k1 = std::min(H, end - i);
            float *L = out.L.data() + i, *R = out.R.data() + i;
            for (size_t k = 0; k < k1; ++k) { const float t = (float)(int)k, v = (g0 + dg * t) * fsin2pi(p0 + di * t); L[k] += gl * v; R[k] += gr * v; }
            ph += inc * H; ph -= std::floor(ph); e0 = e1;
        }
    }
    return out;
}
// Noise burst: band, attack and decay (s), peak 1
Buf burst(Rng& r, double len, double hp, double lp, double att, double tau, int order = 2) {
    Buf b = gaussBuf(r, secs(len));
    envMulX(b, [=](double t) { return rcos01(t / att) * std::exp(-t / tau); });
    hpN(b, hp, order); lpN(b, lp, order);
    normalize(b);
    return b;
}

// ------------------------------------------------------------------ C#2 Sub Drop: +24 st down to KEY over 1.2 s, held
void subDrop(const RenderCtx& c, RenderOut& out) {
    Rng r(32);
    const double fk = keyIn(c.m, 32.0, 64.0), T = 1.2, len = 5.6;
    Buf s = Buf::raw(secs(len));
    double ph = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        const double t = (double)i / FS;
        ph += (t < T ? fk * (double)fexp2((float)(2.0 * std::pow(1.0 - t / T, 2.2))) : fk) / FS; ph -= std::floor(ph);
        const float p = (float)ph;
        s[i] = fsin2pi(p) + 0.126f * fsin2pi(2.f * p) + 0.126f * fsin2pi(3.f * p + 0.047746f);
    }
    envMulX(s, [](double t) { return rcos01(t / 0.005); }, 0.005);
    envMul(s, [](double t) { return t < 1.5 ? 1.0 : std::exp(-6.9078 * (t - 1.5) / 2.0); });
    Buf th = gaussBuf(r, secs(0.05));
    envMulX(th, [](double t) { return std::exp(-t / 0.006); });
    lpN(th, 900, 2);
    addTo(s, th, 0.25 / std::max(1e-9, peakAbs(th)));
    hpN(s, 25, 4);
    envMul(s, [len](double t) { return t > len - 0.1 ? rcos01((len - t) / 0.1) : 1.0; });
    out.dry = dual(s);
}

// ------------------------------------------------------------------ D2 Trailer Hit: the impact template
// Debris: 2-8 kHz grains + 200-800 Hz rubble from 50 ms on, thinning out, L and R independent
St debris(uint64_t seed, double len, double decay) {
    Rng r(seed);
    St d(secs(len));
    for (int ch = 0; ch < 2; ++ch) {
        const size_t n = d.size();
        Buf gr(n), rb(n);
        for (double t = 0.05; t < len - 0.05;) {
            const double gl = 0.005 + 0.015 * r.uni(), a = std::exp(-(t - 0.05) / decay) * (0.4 + 0.6 * r.uni());
            const size_t s0 = secs(t), k1 = secs(gl);
            for (size_t k = 0; k < k1 && s0 + k < n; ++k) gr[s0 + k] += (float)(a * r.gauss() * std::sin(kPi * (double)k / (double)k1));
            t += -std::log(std::max(1e-9, r.uni())) / (40.0 * std::exp(-(t - 0.05) / (0.6 * decay)) + 5.0);
        }
        hpN(gr, 2000, 4); lpN(gr, 8000, 2);
        const size_t on = secs(0.05);
        const Buf g = gaussBuf(r, n - on);
        std::copy(g.begin(), g.end(), rb.begin() + on);
        envMul(rb, [=](double t) { return t < 0.05 ? 0.0 : rcos01((t - 0.05) / 0.02) * std::exp(-(t - 0.05) / decay); });
        tvFilter(rb, SV_BP, [](double t) { return 450.0 * std::exp2(0.7 * std::sin(2 * kPi * 1.7 * t)); }, 0.8, 1);
        Buf& v = ch ? d.R : d.L;
        addTo(v, gr, 0.6 / std::max(1e-12, peakAbs(gr)));
        addTo(v, rb, 1.0 / std::max(1e-12, peakAbs(rb)));
    }
    regularizeIR(d);          // it keeps its grains, but no random cluster may read as a second swell
    envMul(d, [len](double t) { return 1.0 - rcos01((t - 0.5 * len) / (0.5 * len)); });     // no edge at the end
    return d;
}
constexpr uint64_t kTrailerSeed = 33;
// Everything but debris and sub. still: no random motion in the hall (Trailer Swell)
void trailerParts(const RenderCtx& c, bool still, St& dry, St& room, St& hall) {
    const Macros& m = c.m;
    constexpr uint64_t seed = kTrailerSeed;
    Rng r(seed);
    const double fs = keyIn(m, 32.0, 64.0), fk = 2.0 * fs;            // sub, body and thud an octave apart in every key
    const Buf ck = crack(r, 8.0, 1500, 9000);
    Buf bd = Buf::raw(secs(1.0));                                  // body on KEY + partial x1.55, 5 st drop
    {
        double p1 = 0, p2 = 0, e = 5.0 / 12.0; const double ke = std::exp(-1.0 / (0.02 * FS));
        for (size_t i = 0; i < bd.size(); ++i) {
            const double k = fk * (double)fexp2((float)e) / FS; e *= ke;
            p1 += k; p1 -= std::floor(p1); p2 += 1.55 * k; p2 -= std::floor(p2);
            bd[i] = fsin2pi((float)p1) + 0.251189f * fsin2pi((float)p2);
        }
        envMulX(bd, [](double t) { return rcos01(t / 0.002); }, 0.002);
        envMul(bd, [](double t) { return std::exp(-t / 0.22) * (t < 0.6 ? 1.0 : 1.0 - rcos01((t - 0.6) / 0.3)); });
        Buf dv = bd;                                                // asymmetric drive; only its products above 200 Hz stay
        const float g = (float)dbg(8 + 14 * (m.dirt - 0.5)), b0 = (float)std::tanh(0.15), k = 1.f / (1.f - b0);
        for (float& v : dv) v = (ftanh(g * v + 0.15f) - b0) * k;
        hpN(dv, 200, 4);
        addTo(bd, dv, 0.5);
    }
    std::vector<Mode> md;                                           // short metal, derived from KEY
    const double mr[] = {8.0, 11.2, 13.5, 17.9, 21.3, 26.7};
    for (int i = 0; i < 6; ++i) {
        const double f = fs * mr[i], q = std::sqrt(fs * 8.0 / f);
        const double pa = r.bip() * 0.7, pb = r.bip() * 0.7;
        md.push_back({f, 0.6 / (1 + i * 0.3), 0.55 * q, 0.0, pa});
        md.push_back({f * 1.004 + 1.5, 0.4 / (1 + i * 0.3), 0.45 * q, 0.0, pb});
    }
    St metal = modal(md, 1.5, 0.5);
    normalize(metal);
    // thud: a low drum on KEY with skin noise and the crack an octave down, so the mids arrive with the hit
    const double ft = 2.0 * fk;
    St thud = modal({{ft, 1.0, 0.55, 0.0, -0.1}, {ft * 1.59, 0.7, 0.45, 0.0, 0.15}, {ft * 2.65, 0.6, 0.35, 0.0, -0.2}, {ft * 3.9, 0.45, 0.25, 0.0, 0.1}}, 1.0, 0.3);
    normalize(thud);
    Buf sk = gaussBuf(r, secs(0.15));
    envMulX(sk, [](double t) { return rcos01(t / 0.001) * std::exp(-t / 0.025); });
    hpN(sk, 200, 2); lpN(sk, 1400, 4);
    addTo(thud, sk, 0.7 / std::max(1e-12, peakAbs(sk)));
    Buf ckd = resample(ck, 2.0); lpN(ckd, 1200, 2);
    addTo(thud, ckd, dbg(-6) / std::max(1e-12, peakAbs(ckd)));
    normalize(thud);
    dry = St(secs(3.0));
    addTo(dry, ck, dbg(c.crackDb()));
    addTo(dry, bd, dbg(-3));
    addTo(dry, thud);
    addTo(dry, metal, dbg(-14));
    c.check();
    const Buf in = mid(dry);
    Buf rin = in; rin.resize(secs(1.6)); hpN(rin, 150, 2); rin = delayed(rin, 0.005);
    IrSpec rs; rs.rt100 = 1.2; rs.rt1k = 1.2; rs.rt8k = 0.5; rs.lpHz = 5000; rs.hpHz = 100; rs.coherence = 0.4; rs.attackMs = 2; rs.seed = seed + 1; rs.regular = true;
    room = convolve(rin, *irFor(rs, &c.cancel), 0, &c.cancel);
    scale(room, dbg(-6) / std::max(1e-12, peakAbs(room)));
    Buf hin = in; addTo(hin, mid(room)); hpN(hin, 200, 4); hin = delayed(hin, 0.030);
    const double sz = sizeMul(m);
    IrSpec hs; hs.rt1k = 7.0 * sz; hs.rt100 = 6.0 * sz; hs.rt8k = 1.2; hs.lpHz = 9000; hs.hpHz = 50; hs.coherence = 0.65; hs.attackMs = 25;
    hs.modDb = still ? 0 : 2; hs.modHz = 0.5; hs.seed = seed + 2; hs.lenSec = 9.0; hs.regular = true;
    hs.er = 14; hs.erT0 = 0.005; hs.erT1 = 0.08; hs.erDb = -9; hs.erSeed = seed + 3;
    hall = convolve(hin, *irFor(hs, &c.cancel), secs(9.0), &c.cancel);
    const double dk = std::exp2((0.5 - m.dark) * (m.dark < 0.5 ? 2.0 : 2.4)), lpS = 3000 * dk, lpE = 900 * dk;
    tvFilter(hall, SV_LP, [&](double t) { return lpE * std::pow(lpS / lpE, std::exp(-t / 0.67)); }, 0.707, 1);
    scale(hall, dbg(-4) / std::max(1e-12, peakAbs(hall)));
    darkShelf(hall, m, 900, 12); darkShelf(dry, m, 2000, 6);
    if (!still) tailDrift(hall, 1.5, 0.12, seed, secs(3.035) + irSamples(1.92) + irSamples(9.0) - 2);
    c.check();
}
void trailerHit(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    St room, hall;
    trailerParts(c, false, out.dry, room, hall);
    const double fs = keyIn(m, 32.0, 64.0), ref = peakAbs(out.dry), dec = 1.6 * std::sqrt(sizeMul(m));
    if (m.sub) {    // sub on KEY: +7 st settling in 150 ms, 50 ms hold
        Buf sb = Buf::raw(secs(3.0));
        double ph = 0, e = 7.0 / 12.0; const double ke = std::exp(-1.0 / (0.04 * FS));
        for (size_t i = 0; i < sb.size(); ++i) { ph += fs * (double)fexp2((float)e) / FS; ph -= std::floor(ph); e *= ke; sb[i] = fsin2pi((float)ph); }
        envMulX(sb, [](double t) { return rcos01(t / 0.004); }, 0.004);
        envMul(sb, [dec](double t) { return (t < 0.05 ? 1.0 : std::exp(-6.9078 * (t - 0.05) / dec)) * (t > 2.7 ? 1.0 - rcos01((t - 2.7) / 0.3) : 1.0); });
        hpN(sb, 25, 2);
        addTo(out.dry, sb, dbg(-2));
    }
    St deb = debris(kTrailerSeed + 9, 3.0, 1.5);
    out.wet = std::move(hall);
    addTo(out.wet, room);
    addTo(out.dry, deb, dbg(-20) * ref / std::max(1e-12, peakAbs(deb)));
    clipBoth(out, m.dirt < 0.5 ? 1.0 + 2.0 * m.dirt : 2.0 + 8.0 * (m.dirt - 0.5), 150);
    for (St* s : {&out.dry, &out.wet}) envMul(*s, [](double t) { return t > 6.0 ? dbg(-12 * (t - 6.0)) : 1.0; });
}

// ------------------------------------------------------------------ D#2 Distant Thunder: a hit from the next valley
// A soft boom and a train of rolls. Every roll comes from its own direction and the later ones from further away
// (darker, quieter). Everything is heard through a 60 ms pre-delay hall; there is no crack.
void distantThunder(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 36;
    Rng r(seed);
    const double fk = keyIn(m, 36.0, 72.0), len = 4.6, dk = std::exp2((0.5 - m.dark) * 2.0), sz = sizeMul(m);
    const size_t n = secs(len);
    St dry(n);
    // brown-ish noise, three independent sources: left, centre, right
    Buf src[3];
    for (Buf& b : src) {
        b = gaussBuf(r, n);
        double y = 0;
        for (float& v : b) { y = 0.995 * y + 0.05 * v; v = (float)y; }
        hpN(b, 60, 2);
        normalize(b);
    }
    struct Roll { double t, g, pan, tau; };
    std::vector<Roll> rolls;
    double t0 = 0;
    for (int i = 0; i < 13; ++i) {
        rolls.push_back({t0, (i == 0 ? 2.2 : 0.35 + 0.65 * r.uni()) * std::pow(0.87, i), i == 0 ? 0.0 : r.bip() * 0.9, i == 0 ? 0.45 : 0.22 + 0.25 * r.uni()});
        t0 += 0.10 + 0.26 * r.uni();
    }
    for (int k = 0; k < 3; ++k) {
        const double at = k - 1.0;
        envMul(src[k], [&](double t) {
            double e = 0;
            for (const Roll& q : rolls) if (t > q.t) { const double u = t - q.t; e += q.g * std::max(0.0, 1.0 - 1.2 * std::fabs(q.pan - at)) * (1 - std::exp(-u / 0.035)) * std::exp(-u / q.tau); }
            return e * (1 - std::exp(-t / 0.04)) * (t > len - 0.5 ? rcos01((len - t) / 0.5) : 1.0);
        });
    }
    addTo(dry.L, src[0]); addTo(dry.L, src[1], 0.8); addTo(dry.R, src[2]); addTo(dry.R, src[1], 0.8);
    tvFilter(dry, SV_LP, [&](double t) { return (300.0 + 500.0 * std::exp(-t / 1.1)) * dk; }, 0.707, 2);
    filt(dry, Biquad::peak(280, 0.8, 4.0));
    normalize(dry);
    const Buf hinRoll = mid(dry);
    if (m.sub) {
        Buf sb = subLayer(fk * 1.5, fk, 0.05, 0.03, 2.4, len);
        envMul(sb, [len](double t) { return t > len - 0.5 ? rcos01((len - t) / 0.5) : 1.0; });
        addTo(dry, sb, 0.85);
    }
    // a second, quiet octave so the boom has a pitch on small speakers
    Buf oc = subLayer(fk * 3.0, fk * 2.0, 0.05, 0.03, 1.3, 2.0);
    addTo(dry, oc, 0.30);
    softClip(dry, m.dirt < 0.5 ? 0.5 + 4.0 * m.dirt : 2.5 + 14.0 * (m.dirt - 0.5));
    c.check();
    Buf hin = mid(dry); hpN(hin, 90, 2); hin = delayed(hin, 0.060);
    IrSpec hs; hs.rt1k = 5.5 * sz; hs.rt100 = 8.0 * sz; hs.rt8k = 0.7; hs.lpHz = 1500; hs.hpHz = 40; hs.coherence = 0.1; hs.attackMs = 45;
    hs.modDb = 4; hs.modHz = 0.3; hs.seed = seed + 5; hs.lenSec = 9.0;
    St hall = convolve(hin, *irFor(hs, &c.cancel), secs(9.6), &c.cancel);
    lpN(hall, 1100 * dk, 2);
    scale(hall, dbg(-3) * peakAbs(dry) / std::max(1e-12, peakAbs(hall)));
    envMul(hall, [](double t) { return t > 5.0 ? dbg(-5 * (t - 5.0)) : 1.0; });
    monoBelow(dry, 210); monoBelow(hall, 210);
    out.dry = std::move(dry); out.wet = std::move(hall);
}

// ------------------------------------------------------------------ E2 War Drums: an ensemble slam
// Three players in front (0 / 11 / 23 ms, left / centre / right) and a quieter back row of two smaller drums on the
// fifth. Each drum is a bent membrane: air-loaded modes (1 : 1.5 : 2 : 2.44 ... in key) under an inharmonic upper head
// that dies in a tenth of a second, a wooden stick, skin noise and a shell.
void warDrums(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 37;
    Rng r(seed);
    const double fk = keyIn(m, 55.0, 110.0), len = 2.6;
    const double dk = std::exp2((0.5 - m.dark) * 1.8);
    struct Player { double at, cents, pan, mul, db, lp; };
    const Player pl[] = {{0.0, 0, 0.0, 1.0, 0, 9000}, {0.011, -9, -0.55, 1.0, -2, 6500}, {0.023, 7, 0.55, 1.0, -2.5, 6500}, {0.017, 9, -0.85, 1.5, -10, 3500}, {0.034, -12, 0.85, 1.5, -11, 3500}};
    St dry(secs(len));
    Buf send(secs(len));
    for (const Player& p : pl) {
        c.check();
        const double f0 = fk * p.mul * std::exp2(p.cents / 1200.0), hard = 1.0 + 0.10 * r.bip();
        static const double ratio[] = {1.0, 1.504, 1.985, 2.31, 2.44, 2.89, 3.17, 3.48, 3.63, 4.07, 4.61, 5.12, 5.55, 6.17};
        std::vector<Swept> md;
        for (int k = 0; k < 14; ++k) {
            const double q = ratio[k] * (k < 3 ? 1.0 : 1.0 + 0.02 * r.bip()), f = f0 * q;
            const double a = (k == 0 ? 1.0 : k == 1 ? 0.75 : k == 2 ? 0.52 : 0.50 * std::pow(2.3 / q, 0.7)) * (k < 2 ? 1.0 : 0.6 + 0.8 * r.uni());
            const double t60 = k == 0 ? 2.2 : k == 1 ? 1.25 : k == 2 ? 0.85 : 0.55 * std::pow(2.3 / q, 1.1);
            md.push_back({f, a, t60, 0.0, 1.0, k == 0 ? 0.0022 : 0.0011});
        }
        St drum = sweptModal(md, 5.0 * hard, 0.022, len, r);
        Buf x = std::move(drum.L);
        normalize(x);
        addTo(x, burst(r, 0.35, 150, 1000, 0.0015, 0.050), 0.70);                       // the whole head
        addTo(x, burst(r, 0.06, 1000, 4000, 0.0006, 0.008), 0.55 * dbg(c.crackDb()));  // skin slap
        {   // stick: two short wood modes
            const double fw = 780.0 * (1.0 + 0.15 * r.bip());
            St wood = modal({{fw, 1.0, 0.05}, {fw * 2.43, 0.6, 0.03}}, 0.12, 0.2);
            addTo(x, wood.L, 0.30 * dbg(c.crackDb()) / std::max(1e-9, peakAbs(wood.L)));
        }
        filt(x, {Biquad::peak(210 + 40 * r.uni(), 1.6, 2.5), Biquad::peak(420, 1.2, -2.5), Biquad::lp(p.lp * std::min(1.4, dk))});    // shell and distance
        x.resize(secs(len - 0.05));
        envMul(x, [len](double t) { return t > len - 0.65 ? rcos01((len - 0.05 - t) / 0.6) : 1.0; });
        const double g = dbg(p.db) / std::max(1e-12, peakAbs(x)), ang = (p.pan + 1.0) * kPi / 4.0;
        const size_t at = secs(p.at);
        addTo(dry.L, x, g * std::cos(ang) * std::sqrt(2.0), at); addTo(dry.R, x, g * std::sin(ang) * std::sqrt(2.0), at);
        addTo(send, x, g, at);
    }
    dry.resize(secs(len)); send.resize(secs(len));
    {   // drive on the ensemble: the lows stay clean
        St lo, hi; lr4Split(dry, 150, lo, hi);
        const double pk = std::max(1e-12, peakAbs(hi)), g = dbg(2.0 + 14.0 * m.dirt);
        const float gi = (float)(g / pk), go = (float)(pk / std::tanh(g) * dbg(-4.0 * m.dirt));
        shape4x(hi, [gi, go](float v) { return go * ftanh(gi * v); }, 0, secs(0.6));
        for (Buf* b : {&hi.L, &hi.R}) for (size_t i = secs(0.6); i < b->size(); ++i) (*b)[i] = go * ftanh(gi * (*b)[i]);
        dry = std::move(lo); addTo(dry, hi);
    }
    if (m.sub) {
        Buf sb = Buf::raw(secs(2.0));
        const double fs = fk < 64.0 ? fk : fk * 0.5;             // never under 32 Hz
        double ph = 0, e = 5.0 / 12.0; const double ke = std::exp(-1.0 / (0.03 * FS));
        for (size_t i = 0; i < sb.size(); ++i) { ph += fs * (double)fexp2((float)e) / FS; ph -= std::floor(ph); e *= ke; sb[i] = fsin2pi((float)ph); }
        envMulX(sb, [](double t) { return rcos01(t / 0.008); }, 0.008);
        envMul(sb, [](double t) { return std::exp(-t / 0.28) * (t > 1.6 ? 1.0 - rcos01((t - 1.6) / 0.4) : 1.0); });
        addTo(dry, sb, dbg(-10) * peakAbs(dry));
    }
    c.check();
    hpN(send, 70, 2); send = delayed(send, 0.010);
    const double rt = 2.5 * sizeMul(m);
    IrSpec rs; rs.rt100 = rt * 0.9; rs.rt1k = rt; rs.rt8k = rt * 0.35; rs.lpHz = 5000; rs.hpHz = 60; rs.coherence = 0.35; rs.attackMs = 8; rs.modDb = 1; rs.modHz = 0.5;
    rs.seed = seed + 1; rs.regular = true; rs.er = 18; rs.erT0 = 0.006; rs.erT1 = 0.075; rs.erDb = -7; rs.erSeed = seed + 2; rs.lenSec = std::min(7.0, rt * 1.5);
    St room = convolve(send, *irFor(rs, &c.cancel), 0, &c.cancel);
    tvFilter(room, SV_LP, [&](double t) { return dk * (1300.0 + 3200.0 * std::exp(-t / 0.35)); }, 0.707, 1);
    darkShelf(room, m, 500, 16); darkShelf(dry, m, 900, 12);
    scale(room, dbg(-4.5) * peakAbs(dry) / std::max(1e-12, peakAbs(room)));
    out.dry = std::move(dry); out.wet = std::move(room);
    clipBoth(out, 1.0 + 4.0 * m.dirt, 150);
}

// ------------------------------------------------------------------ F2 Metal Hit: a struck free bar, an octave down
constexpr uint64_t kMetalSeed = 34;
// The strike itself: 12 inharmonic modes at 2-8 kHz, not resampled
St cluster(double t60lo, double t60hi, uint64_t sd) {
    Rng rc(sd);
    std::vector<Mode> hm;
    for (int i = 0; i < 12; ++i) {
        const double f = 2000.0 * std::pow(4.0, rc.uni()), a = std::pow(2000.0 / f, 0.7) * (0.5 + 0.5 * rc.uni()), t = t60lo + (t60hi - t60lo) * rc.uni();
        hm.push_back({f, a, t, 0.0, rc.bip() * 0.6});
    }
    St c = modal(hm, t60hi * 1.2, 0.05);
    normalize(c);
    return c;
}
void metalParts(const RenderCtx& c, bool sub, St& lo, St& hall) {
    const Macros& m = c.m;
    constexpr uint64_t seed = kMetalSeed;
    Rng r(seed);
    const double fk = keyIn(m, 100.0, 200.0), fm = 4000.0;           // D3 -> D2 after the octave drop; mallet low-pass
    std::vector<Mode> md;
    const auto addMode = [&](double ratio, double amp) {
        const double f = fk * ratio, t60 = 4.8 * std::sqrt(sizeMul(m)) * std::pow(0.5 / 4.8, clamp01(std::log2(ratio) / std::log2(12.0))), a = amp / (1.0 + std::pow(f / fm, 2.0));
        const double det = 0.2 + 1.0 * r.uni(), pa = 0.2 + 0.15 * r.uni();
        md.push_back({f, a, t60, 0.0, -0.3 - 0.4 * r.uni()});
        if (r.uni() < 0.5) md.push_back({f + det, pa * a, 0.8 * t60, 0.0, 0.3 + 0.4 * r.uni()});
    };
    for (double b : {1.0, 2.756, 5.404, 8.933}) addMode(b, 1.0);
    for (int i = 0; i < 10; ++i) { const double a = 0.2 + 0.3 * r.uni(), q = 1.3 + 10.5 * std::pow(r.uni(), 1.3); addMode(q, a); }
    St s = modal(md, 4.0, 0.15);
    Buf ex = gaussBuf(r, secs(0.004));
    envMulX(ex, [](double t) { return std::exp(-t / 0.0008); });
    lpN(ex, fm, 2);
    addTo(s, ex, 0.3 * peakAbs(s) / std::max(1e-9, peakAbs(ex)));
    normalize(s);
    lo = resample(s, 2.0);
    c.check();
    {   // the first 0.4 s convolved with itself: a smeared, cavernous double
        Buf a = mid(lo); a.resize(secs(0.4));
        envMul(a, [](double t) { return t < 0.3 ? 1.0 : 1.0 - rcos01((t - 0.3) / 0.1); });
        St sc = convolve(a, dual(a));
        lpN(sc, 3000, 2);
        addTo(lo, sc, dbg(-12) * peakAbs(lo) / std::max(1e-12, peakAbs(sc)));
    }
    const double fsub = keyIn(m, 32.0, 64.0);
    if (sub) {
        Buf sb = Buf::raw(secs(3.4));
        for (size_t i = 0; i < sb.size(); ++i) { const double p = fsub * (double)i / FS; sb[i] = fsin2pi((float)(p - std::floor(p))); }
        envMulX(sb, [](double t) { return rcos01(t / 0.004); }, 0.004);
        envMul(sb, [](double t) { return std::exp(-t / 0.7) * (t > 2.4 ? 1.0 - rcos01((t - 2.4) / 1.0) : 1.0); });
        addTo(lo, sb, dbg(-10));
    }
    addTo(lo, body(fsub * 2, 12, 0.004, 0, 0.01, 0.0, 0.25, 0.35), dbg(-8));
    {
        const float g = (float)dbg(m.dirt < 0.5 ? 0.5 + 6.0 * m.dirt : 3.5 + 15.0 * (m.dirt - 0.5)), k = 1.f / std::tanh(g);
        shape4x(lo, [g, k](float x) { return k * ftanh(g * x); }, 0, secs(1.2));
        for (Buf* b : {&lo.L, &lo.R}) for (size_t i = secs(1.2); i < b->size(); ++i) (*b)[i] = k * ftanh(g * (*b)[i]);     // below 1.5 kHz by now
    }
    lpN(lo, 6000, 2);
    lo.L = delayed(lo.L, 5 / FS); lo.R = delayed(lo.R, 5 / FS);      // the strike leads by 0.1 ms
    {
        St strike = cluster(0.2, 0.6, seed * 13 + 1);
        Buf ck = gaussBuf(r, secs(0.006));
        envMulX(ck, [](double t) { return std::exp(-t / 0.0015); });
        hpN(ck, 2000, 2);
        addTo(strike, ck, 0.6 / std::max(1e-12, peakAbs(ck)));
        addTo(lo, strike, dbg(-3 + c.crackDb()) * peakAbs(lo) / std::max(1e-12, peakAbs(strike)));
    }
    envMul(lo, [](double t) { return t > 6.5 ? rcos01((7.9 - t) / 1.4) : 1.0; });          // the modes end at 8 s
    Buf send = mid(lo); hpN(send, 150, 4); send = delayed(send, 0.02);
    const double rt = 5.0 * sizeMul(m), dk = std::exp2((0.5 - m.dark) * 1.6);
    IrSpec hs; hs.rt1k = rt; hs.rt100 = rt; hs.rt8k = 1.2; hs.lpHz = 8000; hs.hpHz = 60; hs.coherence = 0.2; hs.attackMs = 20; hs.modDb = 2; hs.modHz = 0.6;
    hs.seed = seed + 2; hs.lenSec = 8.0;
    hall = convolve(send, *irFor(hs, &c.cancel), secs(8.6), &c.cancel);
    tvFilter(hall, SV_LP, [&](double t) { return dk * 1200.0 * std::pow(4000.0 / 1200.0, std::exp(-t / 0.6)); }, 0.707, 1);
    scale(hall, dbg(-7) * peakAbs(lo) / std::max(1e-12, peakAbs(hall)));
    envMul(hall, [](double t) { return t > 7.0 ? dbg(-14 * (t - 7.0)) : 1.0; });
    const Biquad sh = Biquad::highShelf(1500, -14.0 * (m.dark - 0.5));
    filt(lo, sh); filt(hall, sh);
    monoBelow(lo, 150); monoBelow(hall, 150);
}
void metalHit(const RenderCtx& c, RenderOut& out) { metalParts(c, c.m.sub, out.dry, out.wet); }

// ------------------------------------------------------------------ F#2 Steel Slam: a sheet of steel thrown on a thud
// A real plate's mode set (denser with frequency), bent sharp by the blow, with the sheet bouncing three times.
void steelSlam(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 38;
    Rng r(seed);
    const double fk = keyIn(m, 55.0, 110.0), f11 = keyIn(m, 140.0, 280.0), len = 1.8, sz = std::sqrt(sizeMul(m));
    std::vector<Swept> md;
    constexpr double asp = 0.71;
    for (int a = 1; a <= 7; ++a) for (int b = 1; b <= 9; ++b) {
        const double q = (a * a + asp * asp * b * b) / (1.0 + asp * asp), f = f11 * q * (1.0 + 0.012 * r.bip());
        const double w = 0.45 + 0.55 * r.uni(), pan = r.bip() * 0.75;
        if (f > 5200) continue;
        const double t60 = std::max(0.09, 1.15 * sz * std::pow(150.0 / std::max(150.0, f), 0.62));
        md.push_back({f, w * std::pow(f11 / f, 0.32), t60, pan, 1.0 + 0.5 * r.bip(), 0.0004 + 0.0025 * std::min(1.0, f / 4000.0)});
    }
    const St sheet = sweptModal(md, 0.45, 0.045, len, r);
    St x(secs(len));
    for (const auto& h : {std::pair<double, double>{0.0, 0.0}, {0.029, -9.0}, {0.067, -13.0}, {0.098, -18.0}}) addTo(x, sheet, dbg(h.second), secs(h.first));
    x.resize(secs(len));
    normalize(x);
    for (int ch = 0; ch < 2; ++ch) {        // the clash: short, dense, a little different on each side
        Buf& v = ch ? x.R : x.L;
        addTo(v, burst(r, 0.25, 500, 4500, 0.0004, 0.030), 0.55);
    }
    addTo(x, burst(r, 0.02, 1500, 7000, 0.0002, 0.003), 0.6 * dbg(c.crackDb()));
    {
        St lo, hi; lr4Split(x, 200, lo, hi);
        const double pk = std::max(1e-12, peakAbs(hi)), g = dbg(2.0 + 12.0 * m.dirt);
        const float gi = (float)(g / pk), go = (float)(pk / std::tanh(g));
        shape4x(hi, [gi, go](float v) { return go * ftanh(gi * v); }, 0, secs(0.7));
        for (Buf* b : {&hi.L, &hi.R}) for (size_t i = secs(0.7); i < b->size(); ++i) (*b)[i] = go * ftanh(gi * (*b)[i]);
        x = std::move(lo); addTo(x, hi);
    }
    lpN(x, 5000 * std::exp2((0.5 - m.dark) * 1.6), 2);
    normalize(x);
    darkShelf(x, m, 500, 10);
    Buf th = body(fk, 9, 0.010, 0, 0.01, 0.02, 0.57, len, 1.0);
    tanhDrive(th, 6.0, 1.0);
    addTo(x, th, dbg(-5));
    if (m.sub) addTo(x, body(fk < 64.0 ? fk : fk * 0.5, 7, 0.02, 0, 0.01, 0.03, 0.60, len, 3.0), dbg(-11));
    envMul(x, [len](double t) { return t > len - 0.3 ? rcos01((len - t) / 0.3) : 1.0; });
    c.check();
    Buf send = mid(x); send.resize(secs(1.0)); hpN(send, 160, 2);
    envMul(send, [](double t) { return t > 0.8 ? rcos01((1.0 - t) / 0.2) : 1.0; });
    const double rt = 1.2 * sizeMul(m);
    IrSpec rs; rs.rt100 = rt * 0.8; rs.rt1k = rt; rs.rt8k = rt * 0.45; rs.lpHz = 4500; rs.hpHz = 110; rs.coherence = 0.35; rs.attackMs = 2; rs.modDb = 1;
    rs.seed = seed + 1; rs.regular = true; rs.er = 12; rs.erT0 = 0.004; rs.erT1 = 0.045; rs.erDb = -6; rs.erSeed = seed + 2; rs.lenSec = rt * 1.4;
    St room = convolve(send, *irFor(rs, &c.cancel), 0, &c.cancel);
    lpN(room, 3500 * std::exp2((0.5 - m.dark) * 2.0), 2);
    scale(room, dbg(-9) * peakAbs(x) / std::max(1e-12, peakAbs(room)));
    out.dry = std::move(x); out.wet = std::move(room);
    clipBoth(out, 2.0 + 6.0 * m.dirt, 150);
}

// ------------------------------------------------------------------ G2 Ash Gong: a tam-tam
void ashGong(const RenderCtx& c, RenderOut& out) {
    gongParts(c, out.dry, out.wet);
    fadeOutAt(out.dry, out.dry.size(), 0.5);   // SIZE 100 still rings where the modes end
    for (St* s : {&out.dry, &out.wet}) {
        lpN(*s, 7000, 2);
        darkShelf(*s, c.m, 1500, 12);          // a tilt, not a low-pass: that would take the bloom away
        envMul(*s, [](double t) { return t > 6.0 ? dbg(-14 * (t - 6.0)) : 1.0; });
        monoBelow(*s, 250);
    }
}

// ------------------------------------------------------------------ G#2 Frozen Hit: a boom whose hall freezes into a drone
// The hall's spectrum at 0.2-0.4 s, smoothed, is resynthesised with random phases. Two things keep it from standing
// still: soft partials of KEY that swell and fade on their own, and a slow drift of the whole colour.
void frozenHit(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 35;
    Buf dry; St hall;
    boomParts(c, seed, dry, hall, m.dirt);
    const double B = m.beat(), fadeEnd = std::min(12.0, 2.0 * m.bpb * B * geo3(m.size, 0.55, 1.0, 1.6)), fk = keyIn(m, 32.0, 64.0);
    constexpr size_t N = 8192, hop = 2048, H = N / 2;
    const FftPlan& plan = fftPlan(N);
    Buf re(N), im(N), wa(N), wb(N), win(N);
    for (size_t i = 0; i < N; ++i) win[i] = 0.5f - 0.5f * fcos2pi((float)i / (float)N);
    std::vector<float> mag(H + 1, 0.f), ms(H + 1, 0.f);
    for (int k = 0; k < 5; ++k) {
        const size_t a = secs(0.18 + 0.05 * k);
        for (size_t i = 0; i < N; ++i) { re[i] = a + i < hall.size() ? hall.L[a + i] * win[i] : 0.f; im[i] = a + i < hall.size() ? hall.R[a + i] * win[i] : 0.f; }
        fft(plan, re.data(), im.data(), wa.data(), wb.data());
        for (size_t b = 1; b < H; ++b) {        // L and R from one complex transform
            const float lr = 0.5f * (re[b] + re[N - b]), li = 0.5f * (im[b] - im[N - b]), rr = 0.5f * (im[b] + im[N - b]), ri = 0.5f * (re[N - b] - re[b]);
            mag[b] += std::sqrt(lr * lr + li * li) + std::sqrt(rr * rr + ri * ri);
        }
    }
    for (size_t b = 1; b < H; ++b) {            // smoothed over a third of an octave: no line of the boom's own survives
        const size_t w = std::max<size_t>(4, b / 8), a = b > w ? b - w : 1, e = std::min(H - 1, b + w);
        float s = 0; for (size_t j = a; j <= e; ++j) s += mag[j];
        ms[b] = s / (float)(e - a + 1);
    }
    c.check();
    Rng r(seed * 31 + 5);
    struct Part { double f; Drift d; };
    std::vector<Part> parts;
    for (double q : {2.0, 3.0, 4.0, 6.0, 8.0, 12.0, 16.0}) parts.push_back({fk * q, Drift(r, 0.07, 0.23)});
    St dr(secs(fadeEnd + 0.3) + N);
    std::vector<float> g(H + 1);
    for (size_t pos = 0; pos + N <= dr.size(); pos += hop) {
        const double t = (double)(pos + N / 2) / FS;
        std::fill(g.begin(), g.end(), 1.f);
        for (const Part& p : parts) {
            const double pb = p.f * N / FS, wd = std::max(0.9, 0.006 * pb), pk = dbg(7.0 + 7.0 * p.d.at(t));
            for (size_t b = (size_t)std::max(1.0, pb - 4 * wd); b <= (size_t)(pb + 4 * wd + 1) && b < H; ++b) g[b] += (float)(pk * std::exp(-0.5 * std::pow(((double)b - pb) / wd, 2.0)));
        }
        re[0] = im[0] = re[H] = im[H] = 0.f;
        for (size_t b = 1; b < H; ++b) {
            const float a = ms[b] * g[b], p = (float)r.uni(), q = (float)r.uni();
            const float lr = a * fcos2pi(p), li = a * fsin2pi(p), rr = 0.35f * lr + 0.937f * a * fcos2pi(q), ri = 0.35f * li + 0.937f * a * fsin2pi(q);
            re[b] = lr - ri; im[b] = li + rr; re[N - b] = lr + ri; im[N - b] = rr - li;
        }
        ifft(plan, re.data(), im.data(), wa.data(), wb.data());
        for (size_t i = 0; i < N; ++i) { dr.L[pos + i] += re[i] * win[i]; dr.R[pos + i] += im[i] * win[i]; }
    }
    c.check();
    const double dk = std::exp2((0.5 - m.dark) * 2.0);
    const Drift col(r, 0.09, 0.21);
    tvFilter(dr, SV_LP, [&](double t) { return (900.0 + 1300.0 * std::exp(-t / 1.1)) * dk * std::exp2(0.35 * col.at(t)); }, 0.707, 2);
    hpN(dr, 60, 2);
    tailDrift(dr, 2.0, 0.2, seed + 4);
    {   // level: 100 ms at one beat (from 0.45 s), against the dry peak
        const size_t a = secs(std::max(0.45, std::min(B, 0.5 * fadeEnd)) - 0.05), b = a + secs(0.1);
        const double rr = std::sqrt(0.5 * (std::pow(rms(dr.L, a, b), 2) + std::pow(rms(dr.R, a, b), 2)));
        scale(dr, dbg(-20) * peakAbs(dry) / std::max(1e-12, rr));
    }
    // equal-power hand-over from the real hall, 0.25 -> 0.6 s, then the fade to silence
    const auto xf = [](double t) { return clamp01((t - 0.25) / 0.35); };
    envMul(dr, [&](double t) { return std::sin(0.5 * kPi * xf(t)) * (t < fadeEnd ? 0.5 + 0.5 * std::cos(kPi * t / fadeEnd) : 0.0); });
    envMul(hall, [&](double t) { return std::cos(0.5 * kPi * xf(t)); });
    hall.resize(secs(0.61));
    addTo(hall, dr);
    monoBelow(hall, 200);
    // the boom lets go early and leaves the room to the drone
    envMul(dry, [&](double t) { return t < fadeEnd ? dbg(-11.0 * std::max(0.0, t - 0.25)) * (0.5 + 0.5 * std::cos(kPi * std::pow(t / fadeEnd, 3.0))) : 0.0; });
    out.dry = dual(dry); out.wet = std::move(hall);
}

constexpr uint32_t kSDK = D_SIZE | D_DARK | D_KEY;
const SoundDef kDefs[] = {
    {48, "Deep Boom",      "A deep sub boom in the key, with a dark hall behind it.",              S_IMPACTS, K_HIT, CH_LOW, V_SIZE, kSDK | D_DIRT, F_GRIT, 0, 0, 0, deepBoom},
    {49, "Sub Drop",       "Falls two octaves onto the root and holds it.",                        S_IMPACTS, K_HIT, CH_LOW, V_GAIN, D_KEY, 0, 0, 0, 0, subDrop},
    {50, "Trailer Hit",    "Crack, body, sub, halls and debris: the full trailer slam.",           S_IMPACTS, K_HIT, CH_SELF, V_DRIVE, kSDK | D_DIRT, F_GRIT, 0, 0, 0, trailerHit},
    {51, "Distant Thunder","A hit from far away: soft, dark and rolling.",                         S_IMPACTS, K_HIT, CH_SELF, V_SIZE, kSDK | D_DIRT, 0, 0, 0, 0, distantThunder},
    {52, "War Drums",      "Three big drums slammed together in a large room.",                    S_IMPACTS, K_HIT, CH_SELF, V_DRIVE, kSDK | D_DIRT, 0, 0, 0, 0, warDrums},
    {53, "Metal Hit",      "A struck steel bar, an octave down, ringing in the key.",              S_IMPACTS, K_HIT, CH_SELF, V_DRIVE, kSDK | D_DIRT, F_GRIT, 0, 0, 0, metalHit},
    {54, "Steel Slam",     "A short steel sheet on a thud, for breakdown accents.",                S_IMPACTS, K_HIT, CH_SELF, V_DRIVE, D_SIZE | D_DARK | D_DIRT | D_KEY, 0, 0, 0, 0, steelSlam},
    {55, "Ash Gong",       "A tam-tam that blooms after the strike.",                              S_IMPACTS, K_HIT, CH_SELF, V_SIZE, kSDK, 0, 0, 0, 0, ashGong},
    {56, "Frozen Hit",     "A boom whose hall freezes into a dark drone for two bars.",            S_IMPACTS, K_HIT, CH_SELF, V_SIZE, kSDK | D_DIRT | D_TEMPO, F_GRIT, 0, 0, 0, frozenHit},
};
} // namespace

St trailerHall(const RenderCtx& c) { St d, r, h; trailerParts(c, true, d, r, h); return h; }
St boomHall(const RenderCtx& c) { Buf d; St h; boomParts(c, 31, d, h); return h; }
St metalRing(const RenderCtx& c) {
    St x, h;
    metalParts(c, false, x, h);
    addTo(h, x);
    St ring = sliceFrom(h, secs(0.03));
    hpN(ring, 100, 2);
    const St sh = cluster(1.5, 3.0, kMetalSeed * 13 + 7);
    addTo(ring, sh, dbg(-3) * peakAbs(ring) / std::max(1e-12, peakAbs(sh)));
    return ring;
}
void gongParts(const RenderCtx& c, St& s, St& hall) {
    const Macros& m = c.m;
    constexpr uint64_t seed = 34;
    Rng r(seed);
    const double fk = keyIn(m, 60.0, 120.0), sz = sizeMul(m);
    std::vector<Mode> md = {{fk, 0.15, 6.0, 0.0, -0.2}, {fk + 3.1, 0.12, 5.5, 0.0, 0.3}, {fk * 1.505, 0.12, 5.0, 0.05, -0.5}, {fk * 1.505 + 4.3, 0.10, 4.5, 0.05, 0.5}};
    for (int i = 0; i < 70; ++i) {      // the energy blooms into the 8-30x partials, the highest last
        const double ratio = std::exp2(0.4 + r.uni() * 5.4), oct = std::log2(ratio), w = std::exp(-0.5 * std::pow((oct - std::log2(15.0)) / 1.3, 2.0));
        const double a = 0.5 * (0.08 + w) * (0.5 + r.uni());
        md.push_back({fk * ratio, a, 8.0 * std::pow(ratio, -0.2), 0.03 + 0.10 * oct, r.bip() * 0.5});
    }
    // the dust over them: weak, short modes up to 9 kHz (before: nothing over 4 kHz, and one lone mode at that edge)
    Rng rd(seed + 1);
    for (int i = 0; i < 56; ++i) {
        const double f = 2600 * std::pow(9000.0 / 2600, ((double)i + rd.uni()) / 56), a = 0.10 * std::pow(f / 2600, -1.3) * (0.5 + rd.uni());
        md.push_back({f, a, 5.0 * std::pow(f / 2600, -1.1) * (0.7 + 0.6 * rd.uni()), 0.25 + 0.15 * rd.uni(), rd.bip() * 0.6});
    }
    for (Mode& x : md) { x.fR = x.f * (1.0 + 0.00025 * (0.5 + r.uni())); x.t60 *= std::sqrt(sz); }
    s = modal(md, 7.0, 2.0);
    normalize(s);
    addTo(s, body(fk * 0.75, 12, 0.006, 3, 0.03, 0.01, 0.18, 0.4, 0.5), 0.8);
    c.check();
    IrSpec hs; hs.rt1k = 3.5 * sz; hs.rt100 = 4.0 * sz; hs.rt8k = 1.5; hs.lpHz = 6000; hs.hpHz = 60; hs.coherence = 0.4; hs.attackMs = 20; hs.modDb = 5; hs.modHz = 0.6;
    hs.seed = seed + 3; hs.lenSec = std::min(7.5, 4.0 * sz * 1.6);
    Buf hin = mid(s); hpN(hin, 150, 2);
    hall = convolve(hin, *irFor(hs, &c.cancel), secs(9.0), &c.cancel);
    scale(hall, dbg(-4) * peakAbs(s) / std::max(1e-12, peakAbs(hall)));
}
SoundTable impactSounds() { return {kDefs, (int)(sizeof kDefs / sizeof *kDefs)}; }
} // namespace crater
