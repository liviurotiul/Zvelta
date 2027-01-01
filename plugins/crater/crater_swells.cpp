// CRATER section C4: SWELLS. A recipe returns the FORWARD wet tail in out.dry; the engine reverses it
// and fits it to the time between the note and the bar line, so one render serves every note position and tempo.
#include "crater_sources.h"

namespace crater {
namespace {

// C4 Reverse Boom: the Deep Boom's own dark hall (its send is high-passed at 150 Hz, so no sub drones through the rise).
void reverseBoom(const RenderCtx& c, RenderOut& out) { out.dry = fromPeak(boomHall(c), 0.05); }

// The hall of a sub hit on KEY (D1 36.7 Hz) without random drift: played backwards its rise has to be even.
St subHall(const RenderCtx& c) {
    const Macros& m = c.m;
    Rng r(51);
    const double fk = keyIn(m, 32.0, 64.0);
    Buf sub(secs(7.0)), bd(secs(2.5));
    double ph = 0, pb = 0;
    for (size_t i = 0; i < sub.size(); ++i) {
        const double t = (double)i / FS;
        ph += fk * std::exp2(5.0 / 12.0 * std::exp(-t / 0.025)) / FS; ph -= std::floor(ph);
        sub[i] = (float)((double)fsin2pi((float)ph) * rcos01(t / 0.006) * std::exp(-6.9078 * t / 8.5));
        if (i >= bd.size()) continue;
        pb += 2 * fk * std::exp2(4.0 / 12.0 * std::exp(-t / 0.02)) / FS; pb -= std::floor(pb);
        bd[i] = (float)((double)fsin2pi((float)pb) * rcos01(t / 0.004) * std::exp(-t / 0.35));
    }
    envMul(bd, [](double t) { return 1.0 - rcos01((t - 2.4) / 0.1); });
    Buf dry = sub;
    addTo(dry, bd, dbg(-6));
    addTo(dry, crack(r, 5.0, 400, 4000), dbg(-12));
    {   // harmonics 150-1500 Hz of the driven sub: the tail reads on small speakers
        Buf hv = sub; addTo(hv, bd, 0.5);
        const float g = (float)dbg(14);
        for (float& v : hv) v = ftanh(g * v);
        std::vector<Biquad> q = hpStages(150, 4); q.push_back(Biquad::lp(1500));
        filt(hv, q);
        addTo(dry, hv, dbg(-24) * rms(sub, secs(0.5), secs(3.0)) / std::max(1e-12, rms(hv, secs(0.5), secs(3.0))));
    }
    tanhDrive(dry, 6.0, 1.0);
    std::vector<Biquad> q = hpStages(25, 2); for (const Biquad& b : hpStages(120, 4)) q.push_back(b);
    filt(dry, q);
    c.check();
    IrSpec h; h.rt1k = 4.5 * sizeMul(m); h.rt100 = 5.0 * sizeMul(m); h.rt8k = 1.4; h.lpHz = 3500; h.hpHz = 80;
    h.coherence = 0.3; h.attackMs = 15; h.modDb = 0; h.modHz = 0.4; h.seed = 53; h.lenSec = 3.5; h.regular = true;
    return convolve(delayed(dry, 0.008), *irFor(h, &c.cancel), secs(3.6), &c.cancel);
}

// C#4 Sub Swell: a noise build that opens from 700 to 2600 Hz over the reversed hall of a sub hit.
void subSwell(const RenderCtx& c, RenderOut& out) {
    const double T = 1.9, top = geo3(c.m.dark, 3400, 2600, 1900), lo = geo3(c.m.dark, 850, 700, 560);
    St tail = fromPeak(subHall(c));
    tail.resize(secs(T) + 1);
    Rng r(51 * 11);
    Buf M = gaussBuf(r, secs(T)), S = gaussBuf(r, secs(T));             // written backwards: sample 0 is the bar line
    const auto fc = [=](double t) { const double u = clamp01(1.0 - t / T); return lo * std::pow(top / lo, u * u); };
    tvFilter(M, SV_BP, fc, 0.7, 1); tvFilter(S, SV_BP, fc, 0.7, 1);
    envMul(M, [=](double t) { const double u = clamp01(1.0 - t / T); return dbg(-30.0 * (1.0 - std::pow(u, 1.2))); });
    envMul(S, [=](double t) { const double u = clamp01(1.0 - t / T); return dbg(-30.0 * (1.0 - std::pow(u, 1.2)) - 24.0 + 18.0 * std::pow(u, 1.5)); });
    St b(M.size());
    for (size_t i = 0; i < M.size(); ++i) { b.L[i] = M[i] + S[i]; b.R[i] = M[i] - S[i]; }
    addTo(tail, b, 2.0 * peakAbs(tail) / std::max(1e-12, peakAbs(b)));
    monoBelow(tail, 200);
    out.dry = std::move(tail);
}

// D4 Reverse Bomb: the Classic Bomb's hall, reversed. Its slow build and even decay are for playing backwards; the tail
// starts 150 ms after the hall's peak, because the plateau right after it would play back as a flat arrival.
void reverseBomb(const RenderCtx& c, RenderOut& out) {
    Bomb b; b.seed = 11; b.notchDb = -9; b.hallFlatDb = 3.5;
    b.hallAttMs = 120; b.hallPreMs = 20; b.driftDb = 0; b.hallModDb = 0;
    out.dry = fromPeak(bombHall(c, *c.snare, b), 0.15);
}

// D#4 Delay Swell: the Cannon's pitched snare through a dark 1/16 delay (feedback 70 %); only the repeats play back.
void delaySwell(const RenderCtx& c, RenderOut& out) {
    const Macros& m = c.m;
    St cur = cannonSource(c);
    tanhDrive(cur, 1.0 + 10.0 * m.dirt, 1.0);                           // DIRT: the repeats go through a hotter tape
    normalize(cur);
    const size_t D = (size_t)std::llround(0.25 * m.beat() * FS);
    St echo(secs(3.0));
    const std::vector<Biquad> lp = lpStages(4500 * geo3(m.dark, 1.6, 1.0, 0.6), 2), hp = hpStages(180, 2);
    double g = 0.62;
    for (int k = 1; (size_t)k * D < echo.size() && g > 1e-4; ++k, g *= 0.70) {
        filt(cur, lp); filt(cur, hp);
        addTo(echo, cur, g, (size_t)k * D);
        c.check();
    }
    echo.resize(secs(3.0));
    Buf send = mid(echo); hpN(send, 200, 2);
    const double rt = 2.0 * sizeMul(m);
    IrSpec h; h.rt100 = rt; h.rt1k = rt; h.rt8k = 0.3 * rt; h.lpHz = 3500; h.hpHz = 100; h.coherence = 0.2; h.attackMs = 5; h.seed = 18; h.lenSec = std::min(3.0, 1.25 * rt);
    const St hall = convolve(send, *irFor(h, &c.cancel), echo.size(), &c.cancel);
    addTo(echo, hall, dbg(-18 + 12 * (m.size - 0.5)) * peakAbs(echo) / std::max(1e-12, peakAbs(hall)));      // SIZE: from dry echoes to a wash
    monoBelow(echo, 200);
    fadeOutAt(echo, echo.size(), 0.05);
    out.dry = sliceFrom(echo, D);
    out.swellDb = -28; out.swellExp = 1.0; out.swellBoostDb = 6;        // the repeats already fall 3 dB per 1/16
}

// E4 Trailer Swell: the Trailer Hit's hall and a crash that closes behind it, backwards.
void trailerSwell(const RenderCtx& c, RenderOut& out) {
    St tail = fromPeak(trailerHall(c));
    c.check();
    St cr = synthCrash(33 + 40, 4.5);
    const double top = geo3(c.m.dark, 12000, 8000, 5000), lr = std::log(top / 1200.0);
    tvFilter(cr, SV_LP, [=](double t) { return 1200.0 * std::exp(lr * std::exp(-t / 0.6)); }, 0.707, 2);
    addTo(tail, cr, dbg(-1) * peakAbs(tail) / std::max(1e-12, peakAbs(cr)));
    out.dry = std::move(tail);
}

// F4 Reverse Metal: the Metal Hit's ring with a long bright shimmer on top. It sings upward in KEY.
// The ring is high-passed at 100 Hz: the lift gives low roots back what that takes. A bar's second and third partials
// (x2.76, x5.40) are out of key and slow to die, so played backwards they would carry the pitch: they step back.
void reverseMetal(const RenderCtx& c, RenderOut& out) {
    const double root = keyIn(c.m, 50.0, 100.0), lift = 7.0 * std::log10(1.0 + std::pow(100.0 / root, 4.0));
    out.dry = metalRing(c);
    filt(out.dry, {Biquad::peak(root, 2.5, std::min(9.0, lift)), Biquad::peak(2.756 * root, 7.0, -10), Biquad::peak(5.404 * root, 7.0, -10), Biquad::highShelf(1800, 2.0)});
}

// F#4 Reverse Gong: the Ash Gong from its bloom on.
void reverseGong(const RenderCtx& c, RenderOut& out) {
    St ring, hall;
    gongParts(c, ring, hall);
    addTo(ring, hall);
    St t = fromPeak(ring);
    if (c.m.dark != 0.5) filt(t, Biquad::highShelf(1000, 16.0 * (0.5 - c.m.dark)));      // a tilt: a low-pass would take the bloom away
    out.dry = std::move(t);
}

const SoundDef kDefs[] = {
    {72, "Reverse Boom",  "The boom's dark hall, backwards. Play Deep Boom on the bar.",           S_SWELLS, K_SWELL, CH_SELF, V_SWELL, D_SIZE | D_DARK | D_KEY, 0, 0, 4.0, 48, reverseBoom},
    {73, "Sub Swell",     "A bright build over a reversed sub. Play Deep Boom on the bar.",        S_SWELLS, K_SWELL, CH_SELF, V_SWELL, D_SIZE | D_DARK | D_KEY, 0, 0, 1.9, 48, subSwell},
    {74, "Reverse Bomb",  "The bomb's hall sucked back in. Play Classic Bomb on the bar.",         S_SWELLS, K_SWELL, CH_SELF, V_SWELL, D_SIZE | D_DARK | D_SNARE, 0, 0, 3.0, 38, reverseBomb},
    {75, "Delay Swell",   "Snare echoes in reverse, on the 1/16 grid. Play Cannon on the bar.",    S_SWELLS, K_SWELL, CH_SELF, V_SWELL, D_SIZE | D_DARK | D_DIRT | D_KEY | D_SNARE | D_TEMPO, 0, 0, 2.0, 39, delaySwell},
    {76, "Trailer Swell", "A trailer hall and a crash, backwards. Play Trailer Hit on the bar.",   S_SWELLS, K_SWELL, CH_SELF, V_SWELL, D_SIZE | D_DARK | D_DIRT | D_KEY, 0, 0, 4.0, 50, trailerSwell},
    {77, "Reverse Metal", "The steel ring singing back up. Play Metal Hit on the bar.",            S_SWELLS, K_SWELL, CH_SELF, V_SWELL, D_SIZE | D_DARK | D_KEY, 0, 0, 4.0, 53, reverseMetal},
    {78, "Reverse Gong",  "The gong's bloom, backwards. Play Ash Gong on the bar.",                S_SWELLS, K_SWELL, CH_SELF, V_SWELL, D_SIZE | D_DARK | D_KEY, 0, 0, 4.0, 55, reverseGong},
};
} // namespace
SoundTable swellSounds() { return {kDefs, (int)(sizeof kDefs / sizeof *kDefs)}; }
} // namespace crater
