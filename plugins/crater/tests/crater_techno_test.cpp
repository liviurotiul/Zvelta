// The frozen TECHNO sounds against the figures they were approved with (frozen_figures.h), and what only TECHNO sounds do.
#include "crater_test_kit.h"

#include "frozen_figures.h"

namespace crater_test {
namespace {
struct Setting { int size, dark, dirt, pump, key; double bpm; };
constexpr Setting kSettings[] = {{50, 50, 50, 50, 2, 145}, {50, 50, 50, 50, 2, 135}, {0, 0, 0, 0, 0, 120}, {100, 100, 100, 100, 5, 160}, {20, 80, 30, 70, 9, 138}, {50, 0, 100, 20, 4, 90}};
constexpr int kNumSettings = (int)(sizeof kSettings / sizeof *kSettings), kFrozen[3] = {84, 85, 93};

void asApproved(const Setting& c, int set, int which) {
    Snapshot s; s.size = c.size; s.dark = c.dark; s.dirt = c.dirt; s.pump = c.pump; s.key = c.key; s.milliBpm = (int)std::lround(c.bpm * 1000);
    const SoundDef& d = sound(soundForNote(kFrozen[which]));
    const Frozen& f = kFrozenFigures[which * kNumSettings + set];
    RenderOut r; renderRaw(makeKey(soundForNote(d.note), false, s), nullptr, {}, r);
    St x = r.dry; x.resize(std::max(f.length, std::max(r.dry.size(), r.wet.size()))); addTo(x, r.wet);
    double off = 0, lev = 0;
    for (int i = 0; i < 48; ++i) { const double u = (i + 0.5) / 48; const size_t k = (size_t)((double)f.length * u * u); off = std::max(off, std::fabs((i % 2 ? x.R[k] : x.L[k]) - f.sample[i] * 1e-5)); }
    x.resize(f.length);
    const double lo[4] = {0, 120, 500, 2000}, hi[4] = {120, 500, 2000, 0}, t[5] = {0, 0.05, 0.2, 0.5, 1.2};
    for (int b = 0; b < 4; ++b) {
        St y = x; if (lo[b] > 0) hpN(y, lo[b], 4); if (hi[b] > 0) lpN(y, hi[b], 4);
        for (int w = 0; w < 4; ++w) if (f.level[b * 4 + w] > -80) lev = std::max(lev, std::fabs(levelDb(y, t[w], t[w + 1]) - f.level[b * 4 + w]));
    }
    std::printf("  %-16s %g BPM: samples within %.5f, bands within %.2f dB\n", d.name, c.bpm, off, lev);
    TK_CHECK(off < 3e-4 && lev < 0.12, "%s is frozen, but samples are %.5f and bands %.2f dB off (%g BPM)", d.name, off, lev, c.bpm);
}
} // namespace

void technoSections() {
    if (tk::section("frozen", kNumSettings * 3)) {
        for (int i = 0; i < kNumSettings * 3; ++i) if (tk::mine(i)) asApproved(kSettings[i / 3], i / 3, i % 3);
        if (tk::once()) {   // they keep their own levels and are not matched to the section: they just have to stay
            Snapshot s; s.milliBpm = 145000;
            const double want[3] = {-20.5, -21.0, -17.75};
            for (int k = 0; k < 3; ++k) { const double l = maxShortTerm(play(kFrozen[k], s)); TK_CHECK(std::fabs(l - want[k]) <= 1.25, "%s: %.2f LUFS", sound(soundForNote(kFrozen[k])).name, l); }
        }
    }
    if (tk::section("rumble-swell")) {
        // Reverse Rumble: silent at first, on the bar to the sample, and breathing with the beats
        for (double bpm : {90.0, 145.0, 180.0}) for (double from : {0.0, 2.0}) {
            double depth[2];
            for (int p = 0; p < 2; ++p) {
                Host h; h.bpm = bpm; h.set(P_PUMP, (float)p); h.ppq = from;
                const double B = 60 / bpm, end = (4 - from) * B;
                h.run((size_t)((end + 0.5) * 48000), {{from, kRevRumble, 127}});
                TK_CHECK(std::llabs(h.last() + 2 - std::llround(end * 48000)) <= 1, "Reverse Rumble at %g BPM ends %.4f s off the bar", bpm, (double)h.last() / 48000.0 - end);
                TK_CHECK(h.db(end - 0.1, end) > h.db(0, 0.1) + (from > 0 ? 8 : 14), "Reverse Rumble at %g BPM doesn't rise (%.1f to %.1f dB)", bpm, h.db(0, 0.1), h.db(end - 0.1, end));
                depth[p] = h.db(end - B - 0.06, end - B) - h.db(end - B + 0.012, end - B + 0.06);      // before the last beat against right after it
            }
            std::printf("  %g BPM from beat %g: PUMP 0 / 100 dips %.1f / %.1f dB after the last beat\n", bpm, from + 1, depth[0], depth[1]);
            TK_CHECK(depth[1] > depth[0] + 8, "Reverse Rumble at %g BPM: PUMP dips by %.1f dB, without it %.1f", bpm, depth[1], depth[0]);
        }
        // the pair: a swell under a running kick doesn't cut it
        Host a, b; a.bpm = b.bpm = 145;
        a.run(48000, {{0, kRumble, 127}}); b.run(48000, {{0, kRumble, 127}, {0.5, kRevRumble, 127}});
        TK_CHECK(b.db(0.25, 0.4) > a.db(0.25, 0.4) - 0.5, "Reverse Rumble cuts the Rumble Kick before it");
    }
}

} // namespace crater_test
