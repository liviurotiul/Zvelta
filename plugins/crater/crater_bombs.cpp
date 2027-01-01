// CRATER section C1: SNARE BOMBS and the SYNTH snare every snare sound falls back to.
#include "crater_chains.h"

namespace crater {
namespace {

// ================================================================== the SYNTH snare
// A 14 x 6.5 metal snare hit hard in the middle, built from what a struck snare does, with level targets measured on
// dry acoustic snares (level per octave and time window):
//   - the stick's contact is the loudest thing: all bands peak in the first 2 ms, then everything drops 10-15 dB;
//   - two coupled heads: the fundamental falls 20 dB in about 40 ms and leaves a faint ring; its pitch glides down with
//     its own level (a hard hit stretches the head);
//   - the wires don't follow the head: they are kicked off it once per cycle, stay almost level for 100 ms while it
//     still moves enough to throw them, then fall away quickly. A soft hit throws them for a shorter time, but has
//     more of them against its head, and a duller stick.
// Peak 1, 0.8 s. soft: the take for the soft velocity layer (same drum, other strike).
double snareF1(int key) {                                       // the KEY root or fifth nearest to 196 Hz: always a real snare's register
    double best = 196, d = 1e9;
    for (int iv : {0, 7}) for (int o = 0; o < 6; ++o) { const double f = midiHz(24 + key + iv + 12 * o), e = std::fabs(std::log2(f / 196.0)); if (e < d - 1e-9) { d = e; best = f; } }
    return best;
}
} // namespace
St drumSnare(int key, bool soft) {
    const double f1 = snareF1(key);
    const size_t n = secs(0.8);
    Rng r(soft ? 0x50F7D2u : 0x5A4E7Eu);
    // ---- heads and shell: {ratio, level, decay ms, ring level dB, ring decay ms}. The ring is what the rim leaves over.
    struct M { double rat, a, tau, ringDb, ringTau; };
    static const M md[] = {{1.000, 0.80, 15, -31, 60}, {1.105, 0.50, 14, -31, 60}, {1.228, 0.34, 12, -29, 60}, {1.593, 0.40, 10, -25, 75}, {1.790, 0.34, 8, -99, 1}, {2.136, 0.28, 9, -25, 75}, {2.296, 0.24, 9, -24, 75},
                           {2.653, 0.30, 9, -99, 1}, {2.917, 0.28, 9, -26, 60}, {3.500, 0.25, 8, -28, 60}, {4.060, 0.24, 8, -26, 65}, {4.830, 0.20, 6, -99, 1}, {5.540, 0.17, 6, -29, 50}};
    Buf drum(n);
    const double gl = soft ? 0.035 : 0.085;                     // head stretch at the strike (0.6 / 1.4 semitones)
    for (const M& q : md) {
        const double f = f1 * q.rat / FS, hi = soft ? 1.0 / (1.0 + std::pow(f * FS / 900.0, 2.0)) : 1.0;     // a slow stick doesn't excite the high modes
        const double kg = std::exp(-1.0 / (0.012 * FS)), k1 = std::exp(-1000.0 / (q.tau * FS)), k2 = std::exp(-1000.0 / (q.ringTau * FS)), ka = std::exp(-1.0 / ((q.rat < 1.5 ? 0.0035 : 0.00025) * FS));    // the big low modes need a few ms to get going
        double ph = 0, g = gl, a = q.a * hi, b = q.ringDb < -90 ? 0.0 : q.a * dbg(q.ringDb + 6.0 * (1.0 - hi)), at = 1;
        const size_t end = std::min(n, secs(b > 0 ? 0.75 : q.tau * 0.014));
        for (size_t i = 0; i < end; ++i) {
            ph += f * (1.0 + g); ph -= std::floor(ph);
            drum[i] += (float)((double)fsin2pi((float)ph) * (a + b) * (1 - at));
            g *= kg; a *= k1; b *= k2; at *= ka;
        }
    }
    // ---- stick on head: slap (the head's own dull smack), then the tip
    Buf slap = gaussBuf(r, secs(0.05)), tip = gaussBuf(r, secs(0.03));
    envMulX(slap, [](double t) { return rcos01(t / 0.0004) * std::exp(-t / 0.0025); });
    filt(slap, {Biquad::hp(260), Biquad::lp(1500)}); normalize(slap);
    envMulX(tip, [](double t) { return rcos01(t / 0.0002) * std::exp(-t / 0.0018); });
    filt(tip, {Biquad::hp(1900), Biquad::lp(soft ? 5000 : 8500)}); normalize(tip);
    // ---- wires: twenty strands hitting the head at random moments (sparse noise), thrown once per cycle of the head
    St w(n);
    {
        Rng rw(soft ? 0x31B5u : 0x77C1u);
        const Buf g = gaussBuf(rw, 3 * n);
        double ph = 0, e = gl;
        const double kg = std::exp(-1.0 / (0.012 * FS));
        for (size_t i = 0; i < n; ++i) {
            const double t = (double)i / FS;
            ph += f1 * (1.0 + e) / FS; ph -= std::floor(ph); e *= kg;
            const double throwing = 0.75 * std::exp(-t / 0.045), am = 1.0 + throwing * (double)fsin2pi((float)ph + 0.62f);
            const double fall = soft ? 1.0 / (1.0 + std::pow(t / 0.085, 3.0)) : 1.0 / (1.0 + std::pow(t / 0.115, 3.0));
            const double env = (1.0 - std::exp(-t / 0.0015)) * am * fall * std::exp(-t / 0.16);
            const float hit = std::fabs(g[3 * i + 2]) > 0.9f ? 1.6f : 0.35f;        // about a third of the samples carry most of it
            w.L[i] = (float)(g[3 * i] * hit * env); w.R[i] = (float)((0.93 * g[3 * i] + 0.37 * g[3 * i + 1]) * hit * env);
        }
        filt(w, {Biquad::hp(1100), Biquad::peak(1900, 1.2, -3), Biquad::peak(4300, 1.4, 3), Biquad::peak(6800, 2.0, 2), Biquad::lp(soft ? 6500 : 7500), Biquad::lp(10000)});
        // the shell answers the wires: a broad, quiet body under them
        Buf sh = gaussBuf(rw, n);
        envMul(sh, [](double t) { return std::exp(-t / 0.06); });
        filt(sh, {Biquad::hp(250), Biquad::lp(2000)});
        scale(sh, dbg(-13) / std::max(1e-9, rms(sh, 0, secs(0.05))) * rms(w.L, secs(0.005), secs(0.05)));
        addTo(w, sh, dbg(14));
    }
    St s = dual(drum);
    addTo(s, slap, soft ? 0.35 : 0.60);
    addTo(s, tip, soft ? 0.26 : 0.52);
    addTo(s, w, (soft ? 0.070 : 0.066) / std::max(1e-9, rms(w.L, secs(0.005), secs(0.05))));
    hpN(s, 70, 2);
    // the microphone and its preamp round the strike off (static, a few dB)
    shape4x(s, [](float x) { return ftanh(2.0f * x); }, 0, secs(0.06));
    fadeOutAt(s, n, 0.1);
    normalize(s);
    return s;
}

St cannonSource(const RenderCtx& c) {
    const auto f0 = tonalPeaks(mid(*c.snare), 120.0, 400.0, 1);
    St src = varispeed(*c.snare, f0.empty() ? -9.0 : shiftToKey(f0[0], c.m.key, -12.0, -5.0, -9.0));
    normalize(src);
    return src;
}

namespace {
// ================================================================== the bombs
// D1 Classic Bomb: the reference. 0 ms room into a cave hall that builds under the hit; the tail falls from bright to dark.
// Reverse Bomb (crater_swells.cpp) reverses the same hall with a slower onset.
Bomb classic() {
    Bomb b; b.seed = 11;
    b.notchDb = -9;          // 6 notches where the hall rings: nothing holds the hall down under the hit
    b.eq300 = 0;
    b.hallFlatDb = 3.5;
    return b;
}
// SIZE above DESIGN also moves the point where the tail starts to fall faster, or its last quarter would do nothing.
void sizeKnee(const RenderCtx& c, Bomb& b) { b.tailKnee *= std::max(1.0, sizeMul(c.m)); }
// The synth drum has no room of its own: a little more hall gives the same picture as a recorded snare.
constexpr double kSynthHall = 2.5;
Bomb classicFor(const RenderCtx& c) { Bomb b = classic(); sizeKnee(c, b); if (c.synthSnare) b.hallDb += kSynthHall; return b; }
void classicBomb(const RenderCtx& c, RenderOut& out) { renderBomb(c, *c.snare, classicFor(c), out); }

// C1 Sub Bomb: exactly the Classic Bomb (its halls are shared, so they cost nothing), plus a clean mono sub on KEY that
// drops a fifth in 60 ms. The sub joins after the chain: the drive never touches it.
void subBomb(const RenderCtx& c, RenderOut& out) {
    renderBomb(c, *c.snare, classicFor(c), out);
    if (!c.m.sub) return;
    const double f = keyIn(c.m, 32.0, 64.0), pk = peakAbs(out.dry);     // D1 36.7 Hz, the register of Deep Boom
    Buf s = subLayer(f * 1.5, f, 0.018, 0.003, 1.1, 1.5);
    tanhDrive(s, 5.0, 1.0);                                             // a little 3rd harmonic: C1 must read on small speakers too
    addTo(out.dry, s, dbg(-4) * pk);
}

// D#1 Cannon: the snare pitched down onto the KEY root or fifth, its own unpitched stick on top, a body on the root.
void cannon(const RenderCtx& c, RenderOut& out) {
    const St src = cannonSource(c);
    const double fk = keyIn(c.m, 58.0, 116.0), wSub = clamp01((fk - 90.0) / 26.0);
    Buf bd = body(fk, 4, 0.013, 0, 0.01, 0.0, 1.38, 1.6);
    if (wSub > 0) addTo(bd, body(fk * 0.5, 4, 0.013, 0, 0.01, 0.0, 1.38, 1.6), wSub * dbg(-6));   // the same weight in every key
    envMul(bd, [](double t) { return 1.0 - rcos01((t - 1.2) / 0.38); });   // no step where the body's buffer ends
    Bomb b; b.seed = 12; b.hallFlatDb = 4; b.hall700Db = -3.5;
    b.preDriveDb = 8; b.stickSrc = c.snare; b.stickDb = -2; b.hallRt = 7.0; b.midDriveDb = 7; b.hallDb = -8.3; b.roomDb = -10;
    b.lpStart = 5500; b.lpEnd = 900; b.sendHp = 240; b.sendHpOrder = 4;
    b.preRoom = [&](St& d) { addTo(d, bd, dbg(-6)); normalize(d); };
    sizeKnee(c, b);
    renderBomb(c, src, b, out);
}

// E1 Cathedral Bomb: no room and hardly any drive. 30 ms of nothing, then a very long, slowly opening space.
void cathedralBomb(const RenderCtx& c, RenderOut& out) {
    Bomb b; b.seed = 17; b.hallFlatDb = 4; b.hall700Db = -4;
    b.roomDb = -30; b.hallRt = 8.0; b.hallPreMs = 30; b.hallAttMs = 30; b.hallDb = c.synthSnare ? 1.0 : -2.0; b.hallLowMul = 0.75; b.hallHiMul = 0.5; b.hallCoh = 0.35;
    b.sendHp = 145; b.sendHpOrder = 2; b.erDb = -8;
    b.lpStart = 4200; b.lpEnd = 1700; b.lpTime = 2.5;
    b.notchDb = -9; b.airDb = -12; b.airRt = 1.6; b.octDb = -99;
    b.tailKnee = 3.5; b.tailExtraDbS = 4;
    b.midDriveDb = 2; b.hiDriveDb = 1; b.clipDb = 2; b.eq300 = 0; b.eq3k2 = -3.5; b.snapDb = 3;
    b.hallDb += 6.0 * std::max(0.0, c.m.size - 0.5);                     // the RT stops at 10 s: from there SIZE brings the space closer
    sizeKnee(c, b);
    renderBomb(c, *c.snare, b, out);
}

// F1 Gated Bomb: a gated-reverb wall. The room and hall are lifted by a fixed curve that cancels their decay until the
// gate, so the wall stands level and then stops. The engine cuts it at TAIL (a quarter note by default).
void gatedBomb(const RenderCtx& c, RenderOut& out) {
    Bomb b; b.seed = 18; b.hallFlatDb = 5.5;
    b.roomRt = 1.2; b.roomDb = -3; b.roomLp = 7000;
    b.hallRt = 3.0; b.hallPreMs = 0; b.hallAttMs = 8; b.hallDb = -7; b.hallLowMul = 0.9; b.hallHiMul = 0.6; b.hallCoh = 0.3; b.hallModDb = 1;
    b.sendHp = 150; b.lpStart = 7000; b.lpEnd = 3500; b.lpTime = 1.0;
    b.notchDb = -9; b.airDb = -10; b.airRt = 0.7; b.octDb = -12; b.driftDb = 0;
    b.tailKnee = 1.2; b.tailExtraDbS = 12;
    b.midDriveDb = 8; b.clipDb = 5; b.eq300 = -2;
    b.hallGain = [](double t) { return dbg(9.0 * smooth01(t / 0.45)); };
    renderBomb(c, *c.snare, b, out);
}

// F#1 Pump Bomb: the hall dips on every beat for two bars and breathes back in. PUMP 0 / 0.5 / 1 = 0 / 14 / 24 dB.
void pumpBomb(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    const double B = m.beat(), beats = 2.0 * m.bpb, depth = m.pump <= 0.5 ? 28.0 * m.pump : 14.0 + 20.0 * (m.pump - 0.5), rel = std::max(0.08, 0.2 * B), att = 0.010;
    Bomb b; b.seed = 13; b.hallFlatDb = 3.5; b.hall700Db = -2.5;
    b.hallRt = 6.0; b.hallDb = -8; b.attackBoostDb = 1; b.tailKnee = beats * B; b.tailExtraDbS = 10 / std::max(1.0, sizeMul(m));
    b.hallGain = [=](double t) {
        const double k = std::floor(t / B);
        if (k < 1 || k >= beats) return 1.0;
        const double u = t - k * B;
        return dbg(-depth * (u < att ? rcos01(u / att) : std::exp(-(u - att) / rel)));
    };
    renderBomb(c, *c.snare, b, out);
}

// A struck steel plate on KEY (D3 146.8 Hz): 12 modes, each with a weak, faster-dying partner; mallet at 3 kHz.
St steelPlate(const Macros& m, uint64_t seed) {
    Rng r(seed * 17 + 3);
    const double fk = keyIn(m, 100.0, 200.0);
    static const double rat[] = {1.0, 1.594, 2.136, 2.653, 3.156, 3.652, 4.06, 4.69, 5.24, 5.94, 6.71, 7.55};
    std::vector<Mode> md;
    for (int i = 0; i < 12; ++i) {
        const double f = fk * rat[i] * (i == 0 ? 1.0 : 1.0 + 0.02 * r.bip()), t60 = 4.0 * std::pow(0.1, i / 11.0);
        const double a = 1.0 / (1.0 + std::pow(f / 3000.0, 2.0)) / (1.0 + 0.15 * i), det = 0.5 + 1.5 * r.uni();
        md.push_back({f, a, t60, 0.0, -0.5 * r.uni()});
        md.push_back({f + det, a * 0.2, t60 * 0.6, 0.0, 0.5 * r.uni()});
    }
    St s = modal(md, 4.5, 0.4);
    Buf ex = gaussBuf(r, secs(0.004));
    envMulX(ex, [](double t) { return std::exp(-t / 0.0008); });
    lpN(ex, 3000, 2);
    addTo(s, ex, 0.25 * peakAbs(s) / std::max(1e-9, peakAbs(ex)));
    lpN(s, 6000, 2);
    normalize(s);
    return s;
}
// G1 Metal Bomb: the plate is struck with the snare and rings into the same hall.
void metalBomb(const RenderCtx& c, RenderOut& out) {
    const St plate = steelPlate(c.m, 14);
    Bomb b; b.seed = 14; b.hallFlatDb = 4.5; b.hall700Db = -5;
    b.airDb = -4; b.attackBoostDb = 3; b.lpEnd = 1800; b.driftDb = 1.0; b.hallDb = -8;
    b.postRoom = [&](St& e) { addTo(e, plate, dbg(-8)); };
    if (c.synthSnare) b.hallDb += kSynthHall;
    sizeKnee(c, b);
    renderBomb(c, *c.snare, b, out);
}

// G#1 Tonal Bomb: the snare moved onto KEY (at most 6 semitones) and a sine + triangle body ringing with it in a 7 s hall.
void tonalBomb(const RenderCtx& c, RenderOut& out) {
    const auto f0 = tonalPeaks(mid(*c.snare), 110.0, 500.0, 1);
    const double shift = f0.empty() ? 0.0 : shiftToKey(f0[0], c.m.key, -6.0, 6.0, 0.0), fk = keyIn(c.m, 110.0, 220.0);
    St src = std::fabs(shift) > 0.01 ? varispeed(*c.snare, shift) : *c.snare;
    normalize(src);
    Buf bd = Buf::raw(secs(3.0));
    {
        double ph = 0, g = 2.0 / 12.0;
        const double kg = std::exp(-1.0 / (0.027 * FS));
        for (size_t i = 0; i < bd.size(); ++i) {
            ph += fk * (double)fexp2((float)g) / FS; ph -= std::floor(ph); g *= kg;
            const float s1 = fsin2pi((float)ph), s3 = fsin2pi((float)(3 * ph)), s5 = fsin2pi((float)(5 * ph));
            bd[i] = s1 + 0.4f * (s5 * (1.f / 25.f) - s3 * (1.f / 9.f));
        }
        envMulX(bd, [](double t) { return 1 - std::exp(-t / 0.0008); }, 0.02);
        envMul(bd, [](double t) { return std::exp(-6.9078 * t / 0.8); });
    }
    Bomb b; b.seed = 15; b.hallFlatDb = 8; b.hall700Db = -5;
    b.notches = 0; b.hallNotches = 3; b.notchLo = 100; b.notchHi = 700; b.notchDb = -9; b.driftDb = 0; b.hallModDb = 0;
    b.ringLp = 4000; b.hallRt = 7.0; b.hallPreMs = 20; b.lpStart = 4500; b.lpEnd = 800; b.lpTime = 2.0;
    b.airDb = -3; b.sendHp = 120; b.hallDb = -11; b.hallLowMul = 1.0; b.tailKnee = 2.0; b.tailExtraDbS = 8; b.eq3k2 = 0; b.snapDb = 1.5; b.midDriveDb = 3;
    b.attackBoostDb = 0; b.roomDb = -10;
    b.postRoom = [&](St& e) { addTo(e, bd, dbg(-18)); };
    if (c.synthSnare) b.hallDb += kSynthHall;
    sizeKnee(c, b);
    renderBomb(c, src, b, out);
}

// A1 Blast Bomb: an explosion an octave down under the snare, and rubble that starts falling 40 ms after it.
St rubble(uint64_t seed, double len) {
    Rng r(seed);
    St d(secs(len));
    for (Buf* v : {&d.L, &d.R}) {
        for (double t = 0.040 + 0.004 * r.uni(); t < len - 0.1;) {
            const size_t a = secs(t), n = secs(0.015 + 0.025 * r.uni());
            Buf g = gaussBuf(r, n);
            const double f = 200.0 * std::pow(4.0, r.uni()), lv = std::exp(-6.9078 * (t - 0.04) / (1.2 * 2.2)) * (0.35 + 0.65 * r.uni());
            filt(g, {Biquad::bp(f, 1.6), Biquad::bp(f * 1.3, 0.8)});
            const double e = rms(g);
            envMulX(g, [n](double t2) { const double u = t2 * FS / (double)n; return std::min(1.0, u * 8.0) * std::exp(-4.0 * u) * (1.0 - u); });    // a stone lands: fast on, slow off
            addTo(*v, g, lv / std::max(1e-9, e), a);
            t += -std::log(std::max(1e-9, r.uni())) / (5.0 + 25.0 * std::exp(-(t - 0.04) / 0.5));
        }
    }
    normalize(d);
    return d;
}
void blastBomb(const RenderCtx& c, RenderOut& out) {
    Rng r(16);
    Buf w = gaussBuf(r, secs(0.45));
    envMul(w, [](double t) { return std::exp(-t / 0.06); });
    envMulX(w, [](double t) { return rcos01(t / 0.0008); }, 0.001);
    Buf ex = resample(w, 2.0);                                          // an octave down: twice as long, half as bright
    filt(ex, {Biquad::hp(45), Biquad::lp(2000 * std::exp2(0.5 - c.m.dark)), Biquad::lowShelf(180, 5)});
    normalize(ex);
    const St rb = rubble(161, 2.2);
    Bomb b; b.seed = 16; b.hallFlatDb = 3.5;
    b.hallRt = 5.0; b.hallDb = -8; b.airDb = -4; b.hallLowMul = 1.0; b.sendHp = 80; b.notchDb = -9; b.lpStart = 6000; b.lpEnd = 1500; b.octDb = -10;
    b.midDriveDb = 8; b.eq300 = 0; b.eq3k2 = -3; b.tailKnee = 2.5;
    b.postRoom = [&](St& e) { addTo(e, ex, dbg(-4)); addTo(e, rb, dbg(-9)); };
    if (c.synthSnare) b.hallDb += kSynthHall;
    sizeKnee(c, b);
    renderBomb(c, *c.snare, b, out);
}

constexpr uint32_t kBombDeps = D_SIZE | D_DARK | D_DIRT | D_SNARE;
const SoundDef kDefs[] = {
    {36, "Sub Bomb",      "The Classic Bomb with a tuned sub on the one.",                          S_BOMBS, K_HIT, CH_BOMB, V_DRIVE, kBombDeps | D_KEY, F_GRIT, 0, 0, 0, subBomb},
    {38, "Classic Bomb",  "The reference: a big snare into a dark cave that opens under the hit.",  S_BOMBS, K_HIT, CH_BOMB, V_DRIVE, kBombDeps, F_GRIT, 0, 0, 0, classicBomb},
    {39, "Cannon",        "The snare pitched down into the key, with a chest-hitting body.",        S_BOMBS, K_HIT, CH_BOMB, V_DRIVE, kBombDeps | D_KEY, F_GRIT, 0, 0, 0, cannon},
    {40, "Cathedral Bomb","A clean hit, then a seven-second cathedral opens behind it.",            S_BOMBS, K_HIT, CH_BOMB, V_SIZE, kBombDeps, F_GRIT, 0, 0, 0, cathedralBomb},
    {41, "Gated Bomb",    "A dense wall of room, cut hard after a quarter note.",                   S_BOMBS, K_HIT, CH_BOMB, V_DRIVE, kBombDeps, F_GRIT, 1.0, 0, 0, gatedBomb},
    {42, "Pump Bomb",     "The hall dips on every beat for two bars. PUMP sets how deep.",          S_BOMBS, K_HIT, CH_BOMB, V_DRIVE, kBombDeps | D_PUMP | D_TEMPO, F_GRIT, 0, 0, 0, pumpBomb},
    {43, "Metal Bomb",    "A bomb with a tuned steel plate ringing into the same hall.",            S_BOMBS, K_HIT, CH_BOMB, V_DRIVE, kBombDeps | D_KEY, F_GRIT, 0, 0, 0, metalBomb},
    {44, "Tonal Bomb",    "A snare that sings the key in a long hall.",                             S_BOMBS, K_HIT, CH_BOMB, V_SIZE, kBombDeps | D_KEY, F_GRIT, 0, 0, 0, tonalBomb},
    {45, "Blast Bomb",    "A bomb with a dark explosion and falling rubble.",                       S_BOMBS, K_HIT, CH_BOMB, V_DRIVE, kBombDeps, F_GRIT, 0, 0, 0, blastBomb},
};
} // namespace
SoundTable bombSounds() { return {kDefs, (int)(sizeof kDefs / sizeof *kDefs)}; }
} // namespace crater
