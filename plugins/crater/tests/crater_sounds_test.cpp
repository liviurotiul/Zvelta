// Every sound against what it is meant to be. First on the rendered buffers, over the macros
// and all 12 keys, then played through the engine. Snare sounds use the SYNTH snare: it has to do the job without a file.
#include "crater_test_kit.h"

namespace crater_test {
namespace {

// ------------------------------------------------------------------ the promises, one row per sound
struct Promise {
    int note;
    double d40a, d40b;           // hits: seconds until the level stays 40 dB down, in every key
    double sideA, sideB;         // side against mid, dB
    double lowA, lowB;           // % of the power under 100 Hz
    double quiet;                // no key is quieter than this against the section's level, dB
    double stepFrom;             // where the search for clicks starts: after the attack, the debris or the gate
};
const Promise kPromises[] = {
    // ---- bombs
    {36, 1.8, 4.0, -40, -4, 0, 60, 3.1, 0.12}, {38, 1.8, 4.0, -40, -4, 0, 30, 3.1, 0.12}, {39, 1.8, 4.0, -40, -4, 0, 60, 3.1, 0.12},
    {40, 2.7, 5.0, -40, -4, 0, 30, 3.1, 0.12}, {41, 1.3, 2.2, -40, -3, 0, 30, 3.1, 0.12}, {42, 1.0, 4.0, -40, -4, 0, 30, 3.1, 0.12},
    {43, 1.8, 4.0, -40, -4, 0, 30, 3.1, 0.12}, {44, 1.8, 5.0, -40, -4, 0, 30, 3.1, 0.12}, {45, 1.8, 4.0, -40, -4, 0, 40, 3.1, 2.3},
    // ---- impacts
    {48, 3.5, 5.0, -60, -15, 80, 100, 1.6, 0.15}, {49, 1.5, 4.0, -99, -60, 60, 100, 1.6, 0.15}, {50, 2.9, 5.0, -18, -10, 60, 100, 1.6, 2.2},
    {51, 4.0, 7.0, -20, -8, 40, 100, 1.6, 0.15}, {52, 1.4, 3.0, -17, -8, 40, 100, 1.6, 0.15}, {53, 3.0, 5.1, -25, -8, 45, 100, 1.6, 0.15},
    {54, 0.6, 1.2, -20, -8, 50, 100, 1.6, 0.15}, {55, 3.0, 5.0, -30, -4, 0, 100, 1.6, 0.15}, {56, 2.0, 6.0, -30, -8, 60, 100, 1.6, 0.15},
    // ---- techno. Rumble Kick, Dirty Rumble and Noise Blast keep their own level
    {84, 0.9, 1.6, -99, -4, 55, 100, 99, 99}, {85, 0.5, 1.6, -99, -4, 40, 100, 99, 99}, {86, 0.6, 1.3, -40, -4, 8, 35, 4.0, 0.15},
    {87, 2.5, 5.0, -40, 0, 0, 6, 4.0, 99}, {88, 0.6, 1.2, -40, -2, 0, 6, 4.0, 0.15}, {89, 1.2, 2.2, -40, -4, 65, 92, 4.0, 0.15},
    {90, 2.0, 4.0, -40, -4, 85, 99, 4.0, 0.15}, {91, 0.8, 1.6, -40, -4, 15, 45, 4.0, 0.15}, {92, 0.3, 0.7, -40, -4, 5, 30, 4.0, 0.15}, {93, 0.5, 1.0, -40, -2, 0, 30, 99, 99}};
const Promise* promise(int note) { for (const Promise& p : kPromises) if (p.note == note) return &p; return nullptr; }

// Where the KEY root of a tuned sound is heard: its register, the time window, and the largest error in cents. Impacts,
// risers and swells are measured on the dry part: a room's own modes pull the peak of the sum by up to a quarter tone.
struct Tuning { int note; double root, a, b, cents; bool full; };
const Tuning kTuned[] = {
    {36, 32, 0.15, 1.0, 15, true}, {39, 58, 0.12, 0.8, 10, true}, {43, 100, 0.4, 2.0, 20, true}, {44, 110, 0.05, 0.6, 15, false},
    {48, 32, 0.3, 2.0, 5, false}, {49, 32, 1.35, 2.6, 10, false}, {50, 32, 0.4, 1.2, 15, false}, {51, 36, 0.4, 2.4, 15, false}, {52, 55, 0.2, 1.4, 15, false},
    {53, 50, 0.4, 2.5, 20, false}, {54, 55, 0.1, 0.7, 15, false}, {55, 60, 0.3, 2.0, 10, false}, {56, 32, 0.3, 2.0, 5, false},
    {61, 32, 6.2, 6.43, 40, false}, {62, 256, 6.7, 6.857, 45, false}, {63, 512, 6.7, 6.857, 12, false},       // the first two still glide inside the window
    {72, 128, 0.7, 1.7, 15, false}, {73, 64, 0.7, 1.7, 15, false}, {76, 128, 0.7, 1.7, 30, false}, {77, 50, 0.7, 1.7, 20, false}, {78, 60, 0.7, 1.7, 65, false},       // (the gong's root is two partials 3 Hz apart)
    {86, 46, 0.10, 0.35, 20, false}, {89, 34, 0.15, 0.9, 8, true}, {90, 36, 0.1, 1.2, 8, true}, {91, 98, 0.05, 0.6, 8, true}};
// These follow KEY without a pitch that can be measured: a noise resonance, snare echoes, a driven hall. Section "macros"
// checks that KEY changes them, section "frozen" that the rumbles are as they were approved.
const int kNoPitch[] = {kAir, 75, kRumble, 85, kRevRumble};

// A click is an isolated step. The Pump Bomb dips on purpose, the Factory Clank's crusher works in steps, and the
// Deep Boom at DIRT 100 is a dark hall with short bursts of grit in it: smooth, but far over the window's median
double stepLimit(int note, double other) { return note == kPump ? 31 : note == 92 ? 44 : note == kBoom ? other + 4 : other; }

Snapshot at140() { Snapshot s; s.milliBpm = 140000; return s; }

// the loudness a sound is set by, against its section's level (dB)
double against(const SoundDef& d, const Take& t, double bpm) {
    const size_t n = t.full.size();
    if (d.kind == K_SWELL) return kLevel(t.full, n - 4800, n) + 15;
    if (d.kind == K_RISER) return kLevel(t.full, t.stop - secs(15 / bpm), t.stop) + 19;
    return maxShortTerm(t.full) + (d.section == S_IMPACTS ? 18.79 : 20.54);
}
bool finite(const St& x) { for (size_t i = 0; i < x.size(); ++i) if (!std::isfinite(x.L[i]) || !std::isfinite(x.R[i])) return false; return true; }

void mapSection() {
    TK_CHECK(numSounds() == 43, "%d sounds, the map has 43", numSounds());
    for (int i = 0; i < numSounds(); ++i) {
        const SoundDef& d = sound(i);
        TK_CHECK(std::strlen(d.name) <= 16, "%s: the readout holds 16 characters", d.name);
        TK_CHECK(d.desc && *d.desc && d.render, "%s has no description or no recipe", d.name);
        TK_CHECK(d.note / 12 - 3 == d.section, "%s is in the wrong octave", d.name);
        TK_CHECK(soundForNote(d.note) == i, "%s: note %d is used twice", d.name, d.note);
        TK_CHECK(d.kind != K_SWELL || (soundForNote(d.partner) >= 0 && d.maxSec > 0), "%s needs a partner note and maxSec", d.name);
        TK_CHECK((d.kind == K_RISER) == (d.section == S_RISERS), "%s: wrong kind", d.name);
        TK_CHECK((promise(d.note) != nullptr) == (d.kind == K_HIT), "%s: no promise to test it against", d.name);
        bool tuned = false;
        for (const Tuning& t : kTuned) tuned = tuned || t.note == d.note;
        for (int n : kNoPitch) tuned = tuned || n == d.note;
        TK_CHECK(tuned == ((d.deps & D_KEY) != 0), "%s: tuned, but not tested, or the other way round", d.name);
    }
}

// ------------------------------------------------------------------ as designed, and in the corners of the macros
void designSection(int i, double* lo, double* hi) {
    const SoundDef& d = sound(i);
    const Promise* p = promise(d.note);
    const Snapshot s = at140();
    const Take t = take(d.note, s, false, 2.0), again = take(d.note, s, false, 2.0);
    const St& x = t.full;
    const size_t n = x.size();
    TK_CHECK(std::memcmp(x.L.data(), again.full.L.data(), n * 4) == 0 && std::memcmp(x.R.data(), again.full.R.data(), n * 4) == 0, "%s: two renders differ", d.name);
    TK_CHECK(finite(x) && peakAbs(x) > 0.01, "%s: silent or not finite", d.name);
    const double tp = todb(truePeak(x)), level = against(d, t, 140), corr = lowCorr(x), lows = share(x, 0, 150), side = sideDb(x), low = share(x, 0, 100), end = std::max(std::fabs(x.L[n - 1]), std::fabs(x.R[n - 1]));
    TK_CHECK(tp <= kCeilDb + 0.35, "%s: true peak %.2f dBTP", d.name, tp);
    if (!(d.flags & F_PEAK)) {
        TK_CHECK(level <= 0.3 && level >= -3.0, "%s: %.2f dB from its section's level", d.name, level);
        lo[d.section] = std::min(lo[d.section], level); hi[d.section] = std::max(hi[d.section], level);
    }
    TK_CHECK(end < 1e-3, "%s ends on a step (%.4f)", d.name, end);
    TK_CHECK(corr >= 0.95 || lows < 2, "%s: the lows are not mono (%.3f, %.1f %% under 150 Hz)", d.name, corr, lows);
    TK_CHECK(d.kind != K_RISER || t.dry.size() <= t.land, "%s: dry sound after the bar line", d.name);
    double d40 = 0, air = 0; Step q;
    if (p) {
        d40 = decay(x, 40); air = share(x, 8000, 0, 0.5); q = stepIn(x.L, x.R, p->stepFrom);
        TK_CHECK(side >= p->sideA && side <= p->sideB, "%s: side %.1f dB (%.0f to %.0f)", d.name, side, p->sideA, p->sideB);
        TK_CHECK(low >= p->lowA && low <= p->lowB, "%s: %.0f %% under 100 Hz (%.0f to %.0f)", d.name, low, p->lowA, p->lowB);
        TK_CHECK(air <= 1.0, "%s: %.2f %% of the tail is above 8 kHz", d.name, air);
        TK_CHECK(q.db < stepLimit(d.note, 26), "%s: a step in the tail at %.2f s (%.0f dB)", d.name, q.at, q.db);
    }
    if (d.note == 55) for (double f : {3200.0, 4000.0, 5000.0}) {   // the gong's top thins out instead of stopping at a line
        const double a = share(x, f, f * 1.25, 0.3, 1.0), b = share(x, f * 1.25, f * 1.5625, 0.3, 1.0), fall = 10 * std::log10(a / (b + 1e-30));
        TK_CHECK(fall < 15, "%s falls off an edge: %.0f dB from the third octave at %.0f Hz to the next", d.name, fall, f);
    }
    double worst = 0;
    for (int c = 0; c < 8; ++c) {
        Snapshot k; k.milliBpm = c % 2 ? 90000 : 180000; k.bars = 1;
        k.size = k.dark = c & 1 ? 100 : 0; if (c >= 6) k.dark = 100 - k.dark;
        k.dirt = c & 2 ? 100 : 0; k.pump = c & 4 ? 100 : 0; k.key = (c * 2 + 1) % 12; k.sub = c < 3 || c == 6;
        const St y = play(d.note, k, c == 5, 60.0 / 90 * 4);
        const double top = todb(truePeak(y)), last = std::max(std::fabs(y.L[y.size() - 1]), std::fabs(y.R[y.size() - 1]));
        TK_CHECK(finite(y) && top <= kCeilDb + 0.35 && top > -40 && last < 1e-3, "%s, corner %d: true peak %.2f dBTP, last sample %.4f", d.name, c, top, last);
        if (!p) continue;
        const Step e = stepIn(y.L, y.R, p->stepFrom);
        worst = std::max(worst, e.db);
        TK_CHECK(e.db < stepLimit(d.note, 28), "%s, corner %d: a step at %.2f s (%.0f dB)", d.name, c, e.at, e.db);
    }
    std::printf("  %-16s %5.2f s  %+5.2f dB  %5.2f dBTP  %5.1f ms  %.2f MB  low L/R %.3f (%2.0f %% < 150 Hz)", d.name, (double)n / FS, level, tp, std::min(t.ms, again.ms), t.bytes / 1048576.0, corr, lows);
    if (p) std::printf("  d40 %.2f s  side %5.1f  %2.0f %% < 100 Hz  tail %.0f dB, corners %.0f", d40, side, low, q.db, worst);
    std::printf("\n");
}

// ------------------------------------------------------------------ all 12 keys: in tune, as loud, as long, mono lows
void keysSection(int i) {
    const SoundDef& d = sound(i);
    const Promise* p = promise(d.note);
    const Tuning* tune = nullptr;
    for (const Tuning& t : kTuned) if (t.note == d.note) tune = &t;
    double off[12] = {}, quiet = 99, loud = -99, d0 = 99, d1 = 0, mono = 1, sing = -99;
    for (int key = 0; key < 12; ++key) {
        Snapshot s = at140(); s.key = key;
        const Take t = take(d.note, s);
        if (tune) {
            off[key] = centsOff(tune->full ? t.full : t.dry, keyRoot(key, tune->root), tune->a, tune->b);
            TK_CHECK(std::fabs(off[key]) <= tune->cents, "%s: %+.0f cents off in key %d", d.name, off[key], key);
        }
        const double l = against(d, t, 140), c = lowCorr(t.full);
        quiet = std::min(quiet, l); loud = std::max(loud, l); mono = std::min(mono, c);
        TK_CHECK(c >= 0.95 || share(t.full, 0, 150) < 2, "%s, key %d: the lows are not mono (%.3f)", d.name, key, c);
        if (!(d.flags & F_PEAK)) TK_CHECK(l <= 0.35 && l >= -(p ? p->quiet : 3.0), "%s, key %d: %.1f dB from its section's level", d.name, key, l);
        if (!p) continue;
        const double dk = decay(t.full, 40);
        d0 = std::min(d0, dk); d1 = std::max(d1, dk);
        TK_CHECK(dk >= p->d40a && dk <= p->d40b, "%s, key %d: 40 dB down after %.2f s", d.name, key, dk);
        if (d.section != S_BOMBS || d.note == kGated) continue;
        const double b = bump(t.full), h = share(t.full, 2000, 5000);
        sing = std::max(sing, b);
        TK_CHECK(b <= (d.note == 39 ? 3.5 : d.note == 43 ? 5.0 : d.note == 44 ? 5.2 : 4.0), "%s, key %d: a third-octave band of the tail sticks out by %.1f dB", d.name, key, b);
        TK_CHECK(h <= 26, "%s, key %d: %.0f %% of the energy is between 2 and 5 kHz", d.name, key, h);
    }
    std::printf("  %-16s %+5.1f to %+4.1f dB, low L/R >= %.3f", d.name, quiet, loud, mono);
    if (p) std::printf(", d40 %.2f to %.2f s", d0, d1);
    if (sing > -99) std::printf(", tail bump <= %.1f dB", sing);
    if (tune) { std::printf(", cents"); for (double c : off) std::printf(" %+.0f", c); }
    std::printf("\n");
}

// ------------------------------------------------------------------ the macros
// The dependency tags: a macro that is tagged must change the sound (else its knob is dead and renders are wasted), one
// that isn't must not start a render. And SIZE makes it bigger, DARK darker, no DIRT goes over the ceiling.
void macrosSection(int i) {
    struct Turn { uint32_t dep; const char* name; void (*set)(Snapshot&); };
    static const Turn turns[] = {{D_SIZE, "SIZE", [](Snapshot& s) { s.size = 80; }}, {D_DARK, "DARK", [](Snapshot& s) { s.dark = 80; }}, {D_DIRT, "DIRT", [](Snapshot& s) { s.dirt = 80; }},
                                 {D_PUMP, "PUMP", [](Snapshot& s) { s.pump = 80; }}, {D_KEY, "KEY", [](Snapshot& s) { s.key = 7; }}, {D_TEMPO, "the tempo", [](Snapshot& s) { s.milliBpm = 97000; }},
                                 {D_LENGTH, "LENGTH", [](Snapshot& s) { s.bars = 2; }}};
    const SoundDef& d = sound(i);
    const Promise* p = promise(d.note);
    {
        const Snapshot base;
        const Take ref = take(d.note, base, false, 2.0);
        for (const Turn& t : turns) {
            Snapshot s; t.set(s);
            const bool same = makeKey(i, false, s) == makeKey(i, false, base);
            // the SYNTH snare is tuned to KEY, so snare sounds may follow KEY without the tag
            if (!(t.dep == D_KEY && (d.deps & D_SNARE))) TK_CHECK(same == !(d.deps & t.dep), "%s: %s %s", d.name, t.name, same ? "doesn't start a render" : "starts a render without a tag");
            if (same) continue;
            St a = ref.full, b = play(d.note, s, false, 2.0);
            const size_t n = std::max(a.size(), b.size()); a.resize(n); b.resize(n);
            addTo(b, a, -1.0);
            const double diff = 10 * std::log10(power(b) / power(a) + 1e-30);
            TK_CHECK(diff > -40, "%s: %s changes nothing (%.0f dB)", d.name, t.name, diff);
        }
    }
    const Snapshot base = at140();
    if (p && d.deps & D_SIZE && !(d.flags & F_RAW)) {
        double last = 0, lastFar = -99, lastD40 = 0, d40[2] = {};
        for (int v : {0, 25, 50, 75, 100}) {
            Snapshot s = base; s.size = v;
            const St x = play(d.note, s);
            const double len = (double)x.size() / FS, far = levelDb(x, 0.8, 1.6) - levelDb(x, 0, 0.1), dk = decay(x, 40);
            if (d.section == S_BOMBS && d.note != kGated) TK_CHECK(len > last * 1.03 || (len > last * 0.99 && far > lastFar + 0.7), "%s: SIZE %d is not bigger (%.2f s after %.2f, tail %.1f dB after %.1f)", d.name, v, len, last, far, lastFar);
            TK_CHECK(dk > lastD40 - 0.06, "%s: SIZE %d decays faster (%.2f s after %.2f)", d.name, v, dk, lastD40);
            last = len; lastFar = far; lastD40 = dk;
            if (v == 0) d40[0] = dk;
            d40[1] = dk;
        }
        if (d.note != kGated) TK_CHECK(d40[1] > d40[0] * 1.08, "%s: SIZE 0 to 100 only goes from %.2f to %.2f s", d.name, d40[0], d40[1]);
        std::printf("  %-16s SIZE 0 / 100: -40 dB in %.2f / %.2f s", d.name, d40[0], d40[1]);
    } else std::printf("  %-16s", d.name);
    if (d.deps & D_DARK && !(d.flags & F_RAW)) {
        double first = 0, last = 1e9;
        for (int v : {0, 25, 50, 75, 100}) {
            Snapshot s = base; s.dark = v;
            const St x = play(d.note, s);
            const double hi = d.section == S_BOMBS || (d.section == S_TECHNO && d.kind == K_HIT) ? share(x, 2000, 20000, 0.1, 1.5) : share(x, 500, 0, 0, d.kind == K_HIT ? 3.0 : kEnd);
            if (d.note != kRevRumble) TK_CHECK(hi < last * 1.02, "%s: DARK %d is not darker (%.3f %% after %.3f)", d.name, v, hi, last);
            if (v == 0) first = hi;
            last = hi;
        }
        TK_CHECK(first > (d.kind == K_HIT ? 1.3 : 1.0) * last, "%s: DARK hardly darkens (%.2f %% to %.2f %%)", d.name, first, last);
        std::printf("  DARK 0 / 100: %.2f / %.2f %% highs", first, last);
    }
    if (d.deps & D_DIRT) {   // dirtier hits are brighter: in the first half second more of what is over 100 Hz lies between 1.5 and 8 kHz. Risers and swells
                              // are mostly noise up there already: they just must not get duller
        double top[2] = {};
        for (int v : {0, 25, 75, 100}) {
            Snapshot s = base; s.dirt = v;
            St x = play(d.note, s);
            const double tp = todb(truePeak(x));
            TK_CHECK(tp < kCeilDb + 0.35, "%s, DIRT %d: %.2f dBTP", d.name, v, tp);
            if (v % 100 == 0) { hpN(x, 100, 4); top[v / 100] = 10 * std::log10(share(x, 1500, 8000, 0, d.kind == K_HIT ? 0.5 : kEnd) + 1e-30); }
        }
        TK_CHECK(top[1] > top[0] + (d.kind == K_HIT ? 0.5 : -0.7), "%s: DIRT 100 is duller than DIRT 0 (1.5-8 kHz %.1f dB, was %.1f)", d.name, top[1], top[0]);
        std::printf("  DIRT 0 to 100: 1.5-8 kHz %+.1f dB", top[1] - top[0]);
    }
    {   // SUB off: the lows are gone, the rest is still a full sound. (The booms are mostly sub: what is left of them is quiet)
        Snapshot n = base; n.sub = 0;
        const Take with = take(d.note, base), t = take(d.note, n);
        const double low = share(t.full, 0, 100), level = against(d, t, 140), fall = 10 * std::log10(share(with.full, 0, 100) * power(with.full) / (low * power(t.full) + 1e-30));
        if (!(d.flags & F_PEAK)) {
            TK_CHECK(level > (d.choke == CH_LOW ? -10 : -6.5) && level < 0.35, "%s without SUB is %.1f dB from its section's level", d.name, level);
            TK_CHECK(low < 8 || fall > 12, "%s without SUB: still %.1f %% under 100 Hz, %.1f dB less than with it", d.name, low, fall);
        }
        std::printf("  without SUB: %+.1f dB, %.1f %% < 100 Hz\n", level, low);
    }
}

// ------------------------------------------------------------------ played by the engine
void playedSection(int i) {
    const SoundDef& d = sound(i);
    const Promise* p = promise(d.note);
    double lev[3] = {}, ref = 0;
    for (double fs : {48000.0, 44100.0, 88200.0, 96000.0, 192000.0}) {
        double last = -200; int k = 0;
        for (int v : {30, 80, 127}) {
            if (fs > 100000 && v != 127) continue;
            Host h(fs); h.bpm = 140; h.set(P_LENGTH, 0);
            h.run((size_t)(fs * (p ? 3.0 : 1.9)), {{0, d.note, v}});
            const double l = p ? h.db(0, 0.5) : h.db(0, 1.9);
            TK_CHECK(h.finite() && h.peak() < dbg(-0.8) && h.peak() > 0.003, "%s at %g Hz, velocity %d peaks at %.3f", d.name, fs, v, h.peak());
            TK_CHECK(l > last + 1.5, "%s at %g Hz: velocity %d is not louder (%.1f after %.1f dB)", d.name, fs, v, l, last);
            last = l;
            if (fs != 48000) continue;
            lev[k++] = ref = l;
            if (!p) continue;
            Buf L(h.L.size()), R(h.L.size()); std::copy(h.L.begin(), h.L.end(), L.begin()); std::copy(h.R.begin(), h.R.end(), R.begin());
            const Step q = stepIn(L, R, p->stepFrom);
            TK_CHECK(q.db < stepLimit(d.note, 28), "%s, velocity %d: a step at %.2f s (%.0f dB)", d.name, v, q.at, q.db);
        }
        TK_CHECK(std::fabs(last - ref) < 0.3, "%s is %.2f dB off at %g Hz", d.name, last - ref, fs);
    }
    std::printf("  %-16s velocity 30 / 80 / 127: %.1f / %.1f / %.1f dB", d.name, lev[0], lev[1], lev[2]);
    if (!p) { std::printf("\n"); return; }
    {   // repeats: as loud, never the same samples (unless it is meant to be); the same song always plays the same
        const std::vector<Note> ns = {{0, d.note, 120}, {1, d.note, 120}, {2, d.note, 120}, {3, d.note, 120}, {4, d.note, 120}, {5, d.note, 120}};
        Host h, again;
        h.run(48000 * 3, ns); again.run(48000 * 3, ns);
        TK_CHECK(maxDiff(h.L, again.L) == 0 && maxDiff(h.R, again.R) == 0, "%s: the same song doesn't play the same twice", d.name);
        double lo = 1e9, hi = -1e9, same = 1e9;
        for (int b = 1; b < 6; ++b) {
            const double l = h.db(b * 0.5, b * 0.5 + 0.3);
            if (b > 1) { lo = std::min(lo, l); hi = std::max(hi, l); }
            double e = 0, q = 0;
            for (size_t k = 0; k < 9600; ++k) { const double x = h.L[(size_t)b * 24000 + k], y = h.L[(size_t)(b - 1) * 24000 + k]; e += (x - y) * (x - y); q += y * y; }
            if (b > 1) same = std::min(same, 10 * std::log10(e / (q + 1e-30) + 1e-30));
        }
        TK_CHECK(hi - lo < 1.6, "%s: repeats differ by %.1f dB", d.name, hi - lo);
        TK_CHECK(same > -45 || d.flags & F_FIXED, "%s: two hits in a row are the same (%.0f dB)", d.name, same);
        std::printf("   repeats within %.1f dB, difference %.0f dB", hi - lo, same);
    }
    // TAIL fades to nothing on its note value, GATE (always on for the Gated Bomb) holds and cuts there; neither clicks nor touches the hit
    const auto with = [&](float tail, float gate) { Host h; h.set(P_TAIL, tail); h.set(P_GATE, gate); h.run(48000 * 2, {{0, d.note, 127}}); return h; };
    const Host open = with(0, 0), cut = with(2 / 5.f, 0), gated = with(2 / 5.f, 1);                       // 1/4 note = 0.5 s
    if (d.flags & F_NO_TAIL) { TK_CHECK(maxDiff(open.L, cut.L) == 0 && maxDiff(open.L, gated.L) == 0, "%s must ignore TAIL and GATE", d.name); std::printf("   no TAIL\n"); return; }
    TK_CHECK((double)cut.last() / 48000 < (d.gateBeats > 0 ? 0.59 : 0.502) && (double)gated.last() / 48000 < 0.59, "%s: TAIL 1/4 rings to %.3f s, with GATE to %.3f s", d.name, cut.last() / 48000.0, gated.last() / 48000.0);
    TK_CHECK(cut.db(0, 0.05) > open.db(0, 0.05) - 0.2 && gated.db(0, 0.05) > open.db(0, 0.05) - 0.2, "%s: TAIL touches the hit itself", d.name);
    double step[2];
    for (int g = 0; g < 2; ++g) {   // no sharper edge while it fades than the sound itself had just before
        const Host& t = g ? gated : cut;
        const auto edge = [&t](double a, double b) { double e = 0; for (size_t k = (size_t)(a * 48000) + 4; k < (size_t)(b * 48000); ++k) e = std::max(e, (double)std::fabs(t.L[k] - 4 * t.L[k - 1] + 6 * t.L[k - 2] - 4 * t.L[k - 3] + t.L[k - 4])); return e; };
        step[g] = todb((edge(g ? 0.5 : 0.2, 0.9) + 1e-7) / (edge(g ? 0.3 : 0.05, g ? 0.5 : 0.2) + 1e-7));
        TK_CHECK(step[g] < 6, "%s: %s clicks (%.0f dB)", d.name, g ? "GATE" : "TAIL", step[g]);
    }
    std::printf("   TAIL / GATE step %.0f / %.0f dB\n", step[0], step[1]);
}

// ------------------------------------------------------------------ swells: from nothing, always rising, opening up, arriving on the bar
void swellSection(int note) {
    const SoundDef& d = sound(soundForNote(note));
    const bool echo = note == 75, pumped = note == kRevRumble;                              // echoes and pumps have gaps
    double rise = 99, start = -99, wide = 99;
    for (double sec : {4 * 60 / 140.0, 4 * 60 / 90.0, 2 * 60 / 140.0, 60 / 140.0})
        for (int c = 0; c < 4; ++c) {                                                       // designed, small + open, large + dark, another key
            Snapshot s = at140(); if (c == 1) s.size = s.dark = s.dirt = 0; if (c == 2) s.size = s.dark = s.dirt = 100; if (c == 3) s.key = 8;
            const St x = play(note, s, false, sec);
            const size_t n = x.size(), q = secs(0.25 * 60 / 140.0);
            const double len = (double)n / FS, end = kLevel(x, n - 2400, n);
            TK_CHECK(std::fabs(len - std::min(sec, d.maxSec)) < 0.01, "%s (%.2f s, setting %d) is %.2f s long", d.name, sec, c, len);
            TK_CHECK(finite(x) && todb(truePeak(x)) < kCeilDb + 0.35, "%s (%.2f s, setting %d): %.2f dBTP", d.name, sec, c, todb(truePeak(x)));
            double best = -200; int at = 0;                                                 // the loudest 25 ms before the bar
            for (int k = 0; k < 40 && (size_t)(k + 1) * 1200 <= n; ++k) { const double l = kLevel(x, n - (size_t)(k + 1) * 1200, n - (size_t)k * 1200); if (l > best) { best = l; at = k * 25; } }
            TK_CHECK(at <= (echo || pumped ? 125 : 75), "%s (%.2f s, setting %d) peaks %d ms before the bar", d.name, sec, c, at);
            if (sec < 0.5) continue;                                                        // a one-beat swell has no room for the rest
            std::vector<double> e;
            for (size_t a = n; a >= q; a -= q) e.push_back(kLevel(x, a - q, a));            // backwards in 1/16 notes
            const double first = kLevel(x, 0, 2400) - end, w = sideDb(x, 0.75 * len, len, 200) - sideDb(x, 0, 0.25 * len, 200);
            double r = 99;
            for (size_t k = 0; k + 4 < e.size() && e[k + 4] > end - 40; ++k) r = std::min(r, e[k] - e[k + 4]);
            TK_CHECK(first < (echo || pumped ? -20 : -28), "%s (%.2f s, setting %d) starts only %.1f dB under its end", d.name, sec, c, -first);
            if (!pumped) TK_CHECK(r > (c == 2 ? 2.0 : 3.0), "%s (%.2f s, setting %d) stands still: %.1f dB in a beat", d.name, sec, c, r);
            if (!pumped) TK_CHECK(w > 5, "%s (%.2f s, setting %d) opens by only %.1f dB", d.name, sec, c, w);
            rise = std::min(rise, r); start = std::max(start, first); wide = std::min(wide, w);
        }
    std::printf("  %-16s starts %.0f dB down, at least %.1f dB per beat, opens by %.0f dB\n", d.name, -start, rise, wide);
}

// ------------------------------------------------------------------ risers: on the bar at every length and tempo, loudest and widest there
void riserSection(int note) {
    const SoundDef& d = sound(soundForNote(note));
    const bool vac = note == kVacuum;                                                       // closes a 1/4 beat before the bar
    double minRise = 1e9, minW = 1e9; int runs = 0;
    for (int bars : {1, 2, 4, 8}) for (double bpm : {70.0, 90.0, 140.0, 174.0, 200.0}) for (double bpb : {4.0, 3.5, 3.0}) {
        if (bpb < 4 && (bars != 2 || bpm != 140)) continue;
        if ((bpm == 70 || bpm == 200) && bars != 1 && bars != 4) continue;
        Snapshot s; s.bars = bars; s.milliBpm = (int)(bpm * 1000); s.milliBpb = (int)(bpb * 1000);
        const Take t = take(note, s);
        const St &x = t.full, &dry = t.dry;
        const double beat = 60 / bpm, land = bars * bpb * beat, end = land - (vac ? 0.25 * beat : 0);
        const auto near1 = [](size_t a, double b) { return std::fabs((double)a - b * FS) <= 1.0; };
        ++runs;
        TK_CHECK(near1(t.stop ? t.stop : dry.size(), end) || near1(dry.size(), end), "%s %d bars %.0f BPM: stops at %.5f s, wanted %.5f", d.name, bars, bpm, (double)t.stop / FS, end);
        TK_CHECK(dry.size() <= (size_t)std::llround(end * FS) + 1, "%s %d bars: dry sound after the stop", d.name, bars);
        const double from = note == 65 ? std::max(0.0, land - std::min({land, 2 * bpb * beat, 6.0})) : 0, span = end - from;       // the crash is silent before
        const double rise = levelDb(x, end - 0.1 * span, end) - levelDb(x, from, from + 0.1 * span);
        const double wa = vac ? 0.5 * land : from, w0 = sideDb(x, wa, wa + 0.12 * span, 200), w1 = sideDb(x, end - 0.1 * span, end, 200);
        minRise = std::min(minRise, rise); minW = std::min(minW, w1 - w0);
        TK_CHECK(rise >= 16, "%s %d bars %.0f BPM: rises %.1f dB", d.name, bars, bpm, rise);
        TK_CHECK(w1 >= -10 && w1 <= -1 && w1 - w0 >= 5, "%s %d bars %.0f BPM: side/mid %.1f to %.1f dB", d.name, bars, bpm, w0, w1);
        // loudest at the end: the last 1/2 beat (Vacuum closes before its stop) against every earlier half beat
        const double last = std::max(levelDb(x, end - 0.5 * beat, end), vac ? levelDb(x, end - beat, end - 0.5 * beat) : -200.0);
        for (double a = from; a + beat < end - (vac ? 0.5 * beat : 0); a += 0.5 * beat) TK_CHECK(levelDb(x, a, a + 0.5 * beat) <= last + 0.5, "%s %d bars %.0f BPM: louder at %.2f s than at the bar", d.name, bars, bpm, a);
        if (vac) TK_CHECK(x.size() <= (size_t)std::llround(end * FS) + 1, "Vacuum: sound in the gap");
        if (note == 63 || note == 62) {
            const double c = centsOff(dry, keyRoot(s.key, note == 63 ? 512 : 256), land - 0.12, land), glide = note == 62 ? 95 / land : 0;     // Tension still bends inside the window
            TK_CHECK(std::fabs(c) <= (note == 63 ? (bars == 1 ? 25 : 12) : 32 + glide), "%s %d bars %.0f BPM: arrives %.0f cents from KEY", d.name, bars, bpm, c);
        }
        if (note == 64 || note == 65 || note == kAir) { const double low = share(x, 0, 100); TK_CHECK(low <= 1.6, "%s: %.2f %% under 100 Hz, the drop owns the lows", d.name, low); }
        if (note == 64 || note == kAir) {
            const double a = slopeHz(x, 0, 0.1 * span), b = slopeHz(x, end - 0.6 * beat, end);
            TK_CHECK(b > 3 * a, "%s %d bars %.0f BPM: opens from %.0f to %.0f Hz only", d.name, bars, bpm, a, b);
        }
    }
    std::printf("  %-16s %d lengths, meters and tempos: rises at least %.1f dB, gets at least %.1f dB wider\n", d.name, runs, minRise, minW);
    if (note != 66) return;
    // the snare roll: every stroke on the grid, no two in a row alike
    Snapshot s; s.bars = 2; s.milliBpm = 120000;
    const Buf m = mid(take(66, s).dry);
    int k = 0, off = 0; double alike = -1e9;
    std::vector<float> prev;
    for (double b = 0; b < 8 - 1e-9; b += b < 4 ? 0.25 : 0.125, ++k) {
        const size_t at = secs(b * 0.5), n = secs(0.020);
        double pre = 1e-12, post = 0;
        if (k) {
            for (size_t i = at - secs(0.004); i < at - secs(0.0005); ++i) pre = std::max(pre, (double)std::fabs(m[i] - m[i - 1]));
            for (size_t i = at; i < at + secs(0.004); ++i) post = std::max(post, (double)std::fabs(m[i] - m[i - 1]));
            off += post > 1.5 * pre;
        }
        std::vector<float> cur(m.begin() + at, m.begin() + at + n);
        if (k > 1) {
            double ab = 0, aa = 0, bb = 0;
            for (size_t i = 0; i < n; ++i) { ab += cur[i] * prev[i]; aa += prev[i] * prev[i]; bb += cur[i] * cur[i]; }
            alike = std::max(alike, ab / std::sqrt(aa * bb + 1e-30));
        }
        prev = cur;
    }
    TK_CHECK(off >= 0.95 * (k - 1), "Snare Roll: only %d of %d strokes start on the grid", off, k - 1);
    TK_CHECK(alike < 0.9995, "Snare Roll: two strokes in a row are the same (%.5f)", alike);
}

// ------------------------------------------------------------------ the bombs with a clock inside
void pumpAndGateSection() {
    const double B = 60.0 / 140;
    double dip[3]; int k = 0;
    for (int p : {0, 50, 100}) {                                                            // a dip on every beat, as deep as PUMP says
        Snapshot s = at140(); s.pump = p;
        const St x = play(kPump, s);
        double sum = 0;
        for (int b = 1; b < 7; ++b) sum += levelDb(x, (b - 0.12) * B, b * B) - levelDb(x, b * B + 0.012, b * B + 0.035);
        dip[k++] = sum / 6;
        TK_CHECK(stepIn(x.L, x.R, 0.12).db < stepLimit(kPump, 28), "Pump Bomb, PUMP %d clicks", p);
    }
    std::printf("  Pump Bomb dips %.1f / %.1f / %.1f dB at PUMP 0 / 50 / 100\n", dip[0], dip[1], dip[2]);
    TK_CHECK(dip[0] < 3 && dip[1] > 7 && dip[2] > dip[1] + 4, "Pump Bomb dips %.1f / %.1f / %.1f dB", dip[0], dip[1], dip[2]);
    Host h; h.bpm = 140; h.run(48000 * 2, {{0, kGated, 127}});
    TK_CHECK(h.db(0.6 * B, 0.95 * B) > h.db(0, 0.1) - 16, "Gated Bomb: the wall sags (%.1f after %.1f dB)", h.db(0.6 * B, 0.95 * B), h.db(0, 0.1));
    TK_CHECK(h.db(B + 0.09, B + 0.3) < h.db(0.6 * B, 0.95 * B) - 60, "Gated Bomb rings on after the gate (%.1f dB)", h.db(B + 0.09, B + 0.3));
}
} // namespace

void soundSections() {
    const int n = numSounds();
    if (tk::section("map")) mapSection();
    if (tk::section("design", n)) {
        static const char* const names[kSections] = {"loudness of the bombs (dB)", "loudness of the impacts (dB)", "loudness of the risers (dB)", "loudness of the swells (dB)", "loudness of the techno hits (dB)"};
        double lo[kSections], hi[kSections];
        std::fill(lo, lo + kSections, 1e9); std::fill(hi, hi + kSections, -1e9);
        for (int i = 0; i < n; ++i) if (tk::mine(i)) designSection(i, lo, hi);
        for (int s = 0; s < kSections; ++s) tk::tallySpread(names[s], lo[s], hi[s], 3.0);
    }
    if (tk::section("keys", n)) for (int i = 0; i < n; ++i) if (tk::mine(i)) keysSection(i);
    if (tk::section("macros", n)) for (int i = 0; i < n; ++i) if (tk::mine(i)) macrosSection(i);
    if (tk::section("played", n)) for (int i = 0; i < n; ++i) if (tk::mine(i)) playedSection(i);
    if (tk::section("swells", 8)) for (int k = 0; k < 8; ++k) if (tk::mine(k)) swellSection(k < 7 ? 72 + k : kRevRumble);
    if (tk::section("risers", 7)) for (int k = 0; k < 7; ++k) if (tk::mine(k)) riserSection(60 + k);
    if (tk::section("pump")) pumpAndGateSection();
}

} // namespace crater_test
