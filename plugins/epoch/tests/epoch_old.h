// What old projects depend on (included by epoch_test.cpp after epoch_new.h): every patch of version 1.0 keeps in CLASSIC the level
// and the evenness of its equal notes.
//
// The table holds version 1.0. Strike patches drew random phases there, so their rows are the average of 96 random runs. One run is no
// measure: the mean of 8 equal notes of Leviathan moves by up to 1.6 dB from one random sequence to the next. The other patches
// still draw the same phases after a reset, so their rows are that one run.
// The patches that are played fast also have rows of sixteenths (0.125 s at 120 BPM). The steps of the two arps are in old.arp-steps.
// Left out: short notes of Grid Arp and Night Arp (1.0 lost their first step), A4 played every half second (the tails then add up in
// step with the echo, and any change of phase moves the level by several dB), and sixteenths on pads, choirs, drones and risers.
struct Old10 { int patch, key[6]; float hold, step; int n; float win, level, spread; };   // level: K-weighted, mean of the notes. spread: loudest to softest
const Old10 kOld10[] = {
#include "epoch_old10.inc"
};

// n equal notes or chords: loudness of each
std::vector<double> equalNotes(PluginCore* c, const Old10& r, St* keep = nullptr) {
    std::vector<MidiEvent> ev;
    for (int i = 0; i < r.n; ++i) {
        for (int k : r.key) if (k) ev.push_back(tk::noteOn((int)at(i * r.step), k, 110));
        for (int k : r.key) if (k) ev.push_back(tk::noteOff((int)at(i * r.step + r.hold), k));
    }
    St s = render(c, ev, r.n * r.step);
    const auto l = kWeighted(s.L), q = kWeighted(s.R);
    std::vector<double> v;
    for (int i = 0; i < r.n; ++i) {
        const size_t a = at(i * r.step), b = std::min(l.size(), at(i * r.step + r.win));
        double e = 0;
        for (size_t k = a; k < b; ++k) e += l[k] * l[k] + q[k] * q[k];
        v.push_back(-0.691 + 10.0 * std::log10(e / (double)(b - a) + 1e-12));
    }
    if (keep) *keep = std::move(s);
    return v;
}
// one key held for eight seconds on an arp patch at 120 BPM: loudness of each step after the first second
std::vector<double> stepLevels(PluginCore* c, int key) {
    St s = render(c, {tk::noteOn(0, key, 110), tk::noteOff((int)at(7.9), key)}, 8.0);
    const auto l = kWeighted(s.L), q = kWeighted(s.R);
    std::vector<double> v;
    for (int i = 8; i < 60; ++i) {
        const size_t a = at(0.125 * i), b = at(0.125 * i + 0.1125);
        double e = 0;
        for (size_t k = a; k < b; ++k) e += l[k] * l[k] + q[k] * q[k];
        v.push_back(-0.691 + 10.0 * std::log10(e / (double)(b - a) + 1e-12));
    }
    return v;
}
double meanOf(const std::vector<double>& v) { double s = 0; for (double x : v) s += x / (double)v.size(); return s; }
double spreadOf(const std::vector<double>& v) { return *std::max_element(v.begin(), v.end()) - *std::min_element(v.begin(), v.end()); }

void oldChecks(PluginCore* c) {
    if (tk::section("old.level", kNumOldPatches)) {
        for (int p = 0; p < kNumOldPatches; ++p) {
            if (!tk::mine(p)) continue;
            std::vector<double> slow;
            double was = 0, is = 0, worst = 0, fastWas = 0, fastIs = 0;
            int rows = 0, fast = 0;
            for (const Old10& r : kOld10) {
                if (r.patch != p) continue;
                setPatch(c, p, false);
                render(c, {}, 0.05); c->reset();
                const auto v = equalNotes(c, r);
                const double d = meanOf(v) - r.level, e = spreadOf(v), most = r.step >= 2.0f ? 1.5 : r.step >= 0.5f ? 2.0 : 2.5;
                if (r.step >= 2.0f) slow.push_back(d);
                if (std::fabs(d) > std::fabs(worst)) worst = d;
                was += r.spread; is += e; ++rows;
                if (r.step < 0.2f) { fastWas += r.spread; fastIs += e; ++fast; }
                TK_CHECK(std::fabs(d) <= most, "%s, key %d every %g s: %+.1f dB against 1.0", patch(p).name, r.key[0], r.step, d);
                TK_CHECK(e <= r.spread + 1.5, "%s, key %d every %g s: equal notes are %.1f dB apart, 1.0 had %.1f", patch(p).name, r.key[0], r.step, e, r.spread);
            }
            std::sort(slow.begin(), slow.end());
            const size_t n = slow.size();
            const double med = n ? 0.5 * (slow[(n - 1) / 2] + slow[n / 2]) : 99.0;
            was /= std::max(1, rows); is /= std::max(1, rows);
            std::printf("  1.0 -> CLASSIC %-12s single notes and chords %+.1f dB (median), at most %+.1f dB; equal notes %.1f -> %.1f dB apart\n", patch(p).name, med, worst, was, is);
            TK_CHECK(std::fabs(med) <= 1.0, "%s: single notes are %+.1f dB against 1.0", patch(p).name, med);
            TK_CHECK(is <= was + 0.3, "%s: equal notes are %.1f dB apart, 1.0 had %.1f", patch(p).name, is, was);
            TK_CHECK(fastIs <= fastWas + 0.4 * fast, "%s: equal sixteenths are %.1f dB apart, 1.0 had %.1f", patch(p).name, fastIs / fast, fastWas / fast);
        }
    }
    // the steps of an arp take the start phases in turn: a set that is louder than the others makes one step in five jump
    if (tk::section("old.arp-steps")) {
        for (const char* nm : {"Grid Arp", "Night Arp"})
            for (bool modern : {false, true}) {
                double mean = 0;
                for (int key : {45, 54, 60, 75}) {
                    setPatch(c, patchByName(nm), modern);
                    c->setParam(pSpace, 0.0f); c->setParam(pEcho, 0.0f);
                    const auto v = stepLevels(c, key);
                    double all = 0, sum = 0;
                    int n = 0;
                    for (double x : v) all += x / (double)v.size();
                    for (int g = 0; g < 4; ++g) {      // the same place in the beat has the same octave and accent
                        std::vector<double> same;
                        for (size_t i = (size_t)g; i < v.size(); i += 4) same.push_back(v[i]);
                        if (meanOf(same) > all - 15.0) { sum += spreadOf(same); ++n; }
                    }
                    const double e = sum / std::max(1, n);
                    mean += e / 4.0;
                    TK_CHECK(n > 0 && e < 4.0, "%s, key %d: equal steps are %.1f dB apart", nm, key, e);
                }
                std::printf("%s (%s): equal steps %.1f dB apart without echo and reverb\n", nm, modern ? "MODERN" : "CLASSIC", mean);
                TK_CHECK(mean < 3.0, "%s: equal steps are %.1f dB apart", nm, mean);
            }
    }
    // Octave Bass: its last note still sounds when the next one starts, and a new start against that tail made equal notes uneven
    if (tk::section("old.octave-bass")) {
        for (int key : {28, 33, 40}) {
            setPatch(c, patchByName("Octave Bass"), false);
            const double e = spreadOf(equalNotes(c, {0, {key}, 0.3f, 0.5f, 12, 0.4f, 0, 0}));
            std::printf("Octave Bass in CLASSIC, key %d: twelve equal notes %.1f dB apart\n", key, e);
            TK_CHECK(e < 1.3, "Octave Bass, key %d: equal notes are %.1f dB apart", key, e);
        }
    }
    // Future Lead in MODERN: the oscillators ran on under the long release, so equal notes were 2 to 5 dB apart
    if (tk::section("fix.lead-even")) {
        for (int key : {57, 60, 64, 69, 72})
            for (float step : {0.25f, 0.5f, 1.0f}) {
                setPatch(c, patchByName("Future Lead"));
                c->setParam(pSpace, 0.0f); c->setParam(pEcho, 0.0f);
                St s;
                const double e = spreadOf(equalNotes(c, {0, {key}, 0.6f * step, step, 12, std::min(0.4f, 0.8f * step), 0, 0}, &s));
                double like = 0;      // the same notes must still not be copies
                for (int k = 1; k < 12; ++k) {
                    const float *x = s.L.data() + at(step * (k - 1) + 0.01), *y = s.L.data() + at(step * k + 0.01);
                    double xy = 0, xx = 1e-30, yy = 1e-30;
                    for (size_t i = 0; i < at(0.15); ++i) { xy += x[i] * y[i]; xx += x[i] * x[i]; yy += y[i] * y[i]; }
                    like += xy / std::sqrt(xx * yy) / 11.0;
                }
                std::printf("Future Lead in MODERN, key %d every %.2f s: %.1f dB apart, each like the one before by %.2f\n", key, step, e, like);
                TK_CHECK(e < 1.6, "Future Lead, key %d every %.2f s: equal notes are %.1f dB apart", key, step, e);
                TK_CHECK(like < 0.9, "Future Lead, key %d every %.2f s: repeated notes are copies (%.2f)", key, step, like);
            }
    }
    // Leviathan in MODERN was 1.0 to 1.6 dB weaker than 1.0 in the mids
    if (tk::section("fix.leviathan-mids")) {
        static const struct { int key; double mid; } was[] = {{36, 41.9}, {43, 43.6}, {52, 46.8}};     // 1.0, mean of 32 random runs
        double sum = 0;
        for (const auto& w : was) {
            setPatch(c, patchByName("Leviathan"));
            render(c, {}, 0.05); c->reset();
            St s;
            equalNotes(c, {0, {w.key}, 1.2f, 2.0f, 5, 1.6f, 0, 0}, &s);
            double m = 0;
            for (int i = 0; i < 5; ++i) m += bandDb(s, 250, 4000, at(2.0 * i), at(2.0 * i + 1.6)) / 5.0;
            std::printf("Leviathan in MODERN, key %d: 250-4000 Hz %+.1f dB against 1.0\n", w.key, m - w.mid);
            TK_CHECK(std::fabs(m - w.mid) < 1.3, "Leviathan, key %d: 250-4000 Hz %+.1f dB against 1.0", w.key, m - w.mid);
            sum += (m - w.mid) / 3.0;
        }
        TK_CHECK(std::fabs(sum) < 0.8, "Leviathan: 250-4000 Hz %+.1f dB against 1.0", sum);
    }
}
