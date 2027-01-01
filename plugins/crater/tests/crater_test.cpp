// CRATER tests: the engine, and main(). The sounds are in crater_sounds_test.cpp and crater_techno_test.cpp, the editor
// is in crater_gui_test.cpp. Every section runs alone (--only), scripts/test.py runs them side by side.
#include "crater_test_kit.h"

#include <atomic>
#include <cstring>
#ifdef CRATER_WRAP_FREE
#include <malloc.h>
#endif

// ------------------------------------------------------------------ section "stress": freed memory is overwritten, so a use after free is heard or crashes
static std::atomic<bool> gPoison{false};
#ifdef CRATER_WRAP_FREE                        // the linker sends every free() of this program here (CMakeLists.txt)
extern "C" void __real_free(void* p);
extern "C" void __wrap_free(void* p);
extern "C" void __wrap_free(void* p) {
#ifdef _WIN32
    if (p && gPoison.load(std::memory_order_relaxed)) std::memset(p, 0x7F, _msize(p));                  // as floats: 3.4e38
#else
    if (p && gPoison.load(std::memory_order_relaxed)) std::memset(p, 0x7F, malloc_usable_size(p));
#endif
    __real_free(p);
}
#endif

namespace crater_test {
namespace {
struct Sig { int n, d; double bpb() const { return n * 4.0 / d; } };

// ================================================================== landing on the bar line
void landingSwells() {
    int runs = 0; long long worst = 0;
    const auto land = [&](double fs, double bpm, Sig g, double at, int block) {
        Host h(fs); h.bpm = bpm; h.num = g.n; h.den = g.d; h.block = block;
        h.ppq = g.bpb() * 1.5;
        const double spb = 60 / bpm * fs, start = h.ppq, target = g.bpb() * 3;
        h.run((size_t)((target - start) * spb + fs * 0.2), {{at, kRevBomb, 127}});
        const long long err = h.last() + 2 - std::llround((target - start) * spb);                     // the sample before the bar is 0
        worst = std::max(worst, std::llabs(err)); ++runs;
        TK_CHECK((double)std::llabs(err) <= std::max(1.0, fs / 48000), "swell: %g BPM %d/%d %g Hz, note at %.2f, blocks of %d: lands %lld samples off", bpm, g.n, g.d, fs, at, block, err);
    };
    for (Sig g : {Sig{4, 4}, Sig{7, 8}, Sig{3, 4}, Sig{5, 4}}) {
        const double b = g.bpb();
        for (double bpm : {70.0, 90.0, 120.0, 140.0, 181.37, 200.0}) {
            for (double at : {b * 2, b * 2 + 0.5, b * 3 - 0.4, b * 2 - 0.02, b * 2 + 0.02}) land(48000, bpm, g, at, 333);       // the last two: sloppy downbeats
            for (double fs : {44100.0, 96000.0}) land(fs, bpm, g, b * 2 + 0.5, 333);
        }
        for (int block : {64, 1024, 4096}) land(48000, 128, g, b * 2 + 1, block);
    }
    for (double fs : {88200.0, 192000.0}) land(fs, 140, {4, 4}, 8, 512);
    land(48000, 140, {4, 4}, 8.5, 1);
    std::printf("  swells: %d landings, worst error %lld samples\n", runs, worst);
    {   // every other swell too
        for (int i = 0; i < numSounds(); ++i) if (sound(i).kind == K_SWELL) {
            Host h; h.bpm = 132; h.run((size_t)(48000 * 2.2), {{2, sound(i).note, 127}});
            const long long err = h.last() + 2 - std::llround(4 * 60 / 132.0 * 48000);
            TK_CHECK(std::llabs(err) <= 1, "%s lands %lld samples off", sound(i).name, err);
        }
    }
    {   // no bar position from the host: bar lines count from 0. No time signature: 4/4
        Host h; h.sendBar = false; h.num = 0; h.den = 0;
        h.run(48000 * 3, {{1.0, kRevBomb, 127}});
        TK_CHECK(std::llabs(h.last() + 2 - 96000) <= 1, "without bar data the swell ends at %lld", h.last());
    }
}
void landingRisers() {
    int runs = 0; long long worst = 0;
    const auto land = [&](int note, double fs, double bpm, int len, Sig g, double at) {
        const double b = g.bpb(), bars = 1 << len, spb = 60 / bpm * fs, start = b - 0.25, target = b * (1 + bars);
        Host h(fs); h.bpm = bpm; h.num = g.n; h.den = g.d; h.block = 480;
        h.set(P_LENGTH, (float)len / 3.f); h.set(P_GATE, 1.f);
        h.ppq = start;
        h.run((size_t)((target - start) * spb + fs * 0.3), {{at, note, 127}});
        const double t = (target - start - (note == kVacuum ? 0.25 : 0)) * spb;
        const long long err = h.last(kQuiet) + 2 - std::llround(t);
        worst = std::max(worst, std::llabs(err)); ++runs;
        TK_CHECK(std::llabs(err) <= 2, "%s: %g bars %d/%d %g BPM %g Hz, note at %.2f: lands %lld samples off", sound(soundForNote(note)).name, bars, g.n, g.d, bpm, fs, at, err);
        if (note != kVacuum) TK_CHECK(h.db(t / fs - 0.06, t / fs - 0.01) > h.db(t / fs - 0.5, t / fs - 0.45), "%s is not loudest at the bar", sound(soundForNote(note)).name);
    };
    for (Sig g : {Sig{4, 4}, Sig{7, 8}, Sig{3, 4}}) for (double at : {g.bpb(), g.bpb() + 1.0}) {
        for (int len : {0, 1}) for (double fs : {48000.0, 44100.0}) land(kAir, fs, 140, len, g, at);
        for (double bpm : {70.0, 200.0}) land(kAir, 48000, bpm, 1, g, at);
    }
    for (int i = 0; i < numSounds(); ++i) if (sound(i).kind == K_RISER && sound(i).note != kAir) land(sound(i).note, 48000, 128, 1, {4, 4}, 4.0);
    std::printf("  risers: %d landings, worst error %lld samples\n", runs, worst);
}

// ================================================================== loops, stops, jumps, tempo changes
void transportSection() {
    {   // stopped: full length at the last known tempo
        Host h; h.playing = false; h.bpm = 100;
        h.run(48000 * 4, {{0.0, kRevBomb, 127}});
        TK_CHECK(std::llabs(h.last() + 2 - (long long)(2.4 * 48000)) <= 1, "stopped: swell ends at %.4f s, not 2.4", h.last() / 48000.0);
    }
    struct Loop { double bpm; Sig g; };
    for (const Loop& l : {Loop{120, {4, 4}}, Loop{87, {4, 4}}, Loop{174, {7, 8}}, Loop{140, {3, 4}}}) {
        // a swell in the last bar lands on the loop end; the note just before the wrap belongs to the next pass; a riser
        // longer than the loop lands on the loop end
        const double b = l.g.bpb(), spb = 60 / l.bpm * 48000;
        const auto looped = [&](double at, int note, double beats) {
            Host h; h.bpm = l.bpm; h.num = l.g.n; h.den = l.g.d; h.looping = true; h.loopStart = b; h.loopEnd = 3 * b; h.ppq = b;
            if (note == kAir) h.set(P_GATE, 1);
            h.run((size_t)(5 * b * spb), {{at, note, 127}});
            const double off = (double)h.last(note == kAir ? kQuiet : 0.f) + 2 - beats * spb;
            TK_CHECK(std::fabs(off) <= 3, "loop, %g BPM %d/%d: note %d at beat %.2f lands %.0f samples off", l.bpm, l.g.n, l.g.d, note, at, off);
        };
        looped(2.25 * b, kRevBomb, 2 * b);
        looped(3 * b - 0.01, kRevBomb, 3 * b);
        looped(b, kAir, 2 * b);
    }
    {   // stop and relocation while something is on its way: it fades out, hits ring on
        for (int jump = 0; jump < 2; ++jump) {
            Host h;
            h.onBlock = [&](Host& x, size_t p) { if (p == 256 * 200) { if (jump) x.ppq += 7.3; else x.playing = false; } };
            h.run(48000 * 4, {{0.0, kAir, 127}});
            const double t = 256 * 200 / 48000.0;
            TK_CHECK((double)h.last(kQuiet) / 48000.0 < t + 0.06, "%s: the riser goes on until %.3f s", jump ? "jump" : "stop", h.last(kQuiet) / 48000.0);
            TK_CHECK(tk::maxStep(h.L, (size_t)(t * 48000), (size_t)((t + 0.1) * 48000)) < 0.02, "click when the transport moves");
        }
        Host h;
        h.onBlock = [&](Host& x, size_t p) { if (p == 256 * 100) x.playing = false; };
        h.run(48000 * 3, {{0.0, kBoom, 127}});
        TK_CHECK(h.db(1.5, 2.0) > -40, "a hit stops ringing when the transport stops");
    }
    {   // "playing" at a position that never moves (a host that keeps no song position): no bar line comes, so what is on
        // its way fades out instead of repeating one block for ever, and a new swell plays freely
        Host h;
        h.onBlock = [](Host& x, size_t p) { x.ppq = 2 + (p / 256 % 4) * 256.0 / 24000; };      // as the wrappers split a block of 1024
        h.run(48000 * 3, {{2.0, kAir, 127}, {2.0, kRevBomb, 127}});
        TK_CHECK((double)h.last(kQuiet) / 48000.0 < 0.35, "position stands still: the riser goes on until %.3f s", h.last(kQuiet) / 48000.0);
        h.run(48000 * 4, {{2.0, kRevBomb, 127}});
        TK_CHECK(h.first(kQuiet) >= 0 && std::llabs(h.last() + 2 - 2 * 48000) <= 1, "position stands still: the swell ends at %.4f s, not 2", h.last() / 48000.0);
    }
    for (double to : {120.6, 150.0, 80.0}) {   // a small drift and a jump of the tempo both still land on the bar
        Host h; h.set(P_GATE, 1); h.set(P_LENGTH, 0);
        double at = 0;
        h.onBlock = [&](Host& x, size_t p) { if (p == 256 * 150) { at = (double)p + (4 - x.ppq) * 60 / to * x.fs; x.bpm = to; } };
        h.run(48000 * 4, {{0.0, kAir, 127}, {0.0, kRevBomb, 127}});
        TK_CHECK(std::fabs((double)h.last(kQuiet) + 2 - at) <= 3, "120 -> %g BPM lands %.0f samples off", to, (double)h.last(kQuiet) + 2 - at);
    }
}

// block sizes and sample rates change nothing
void blocksSection() {
    const std::vector<Note> song = {{0.0, kAir, 127}, {0.3, kClassic, 90}, {1.0, kRumble, 127}, {1.5, kRumble, 80}, {2.1, kRevBomb, 100}, {4.0, kClassic, 127}, {4.5, kPump, 100}, {5, kBoom, 60}};
    std::vector<float> ref;
    for (int b : {256, 1, 7, 37, 64, 511, 1024, 4096}) {
        Host h; h.bpm = 137; h.block = b;
        h.set(P_LENGTH, 0);
        h.run(48000 * 4, song);
        if (ref.empty()) ref = h.L;
        else TK_CHECK(maxDiff(ref, h.L) < 2e-4, "blocks of %d differ by %.6f", b, maxDiff(ref, h.L));
    }
    double lev = 0;
    for (double fs : {48000.0, 22050.0, 44100.0, 88200.0, 96000.0, 192000.0}) {
        Host h(fs); h.bpm = 137; h.set(P_LENGTH, 0);
        h.run((size_t)(fs * 4), song);
        const double l = tk::rmsDb(h.L, 0, h.L.size());
        if (fs == 48000) lev = l;
        TK_CHECK(h.finite() && std::fabs(l - lev) < 0.3, "%g Hz: %.2f dB, %.2f at 48 kHz", fs, l, lev);
    }
}

// ================================================================== chokes, velocity, TAIL, GATE, SPACE, VOLUME
void voicesSection() {
    const double B = 0.5;
    {   // chokes stay inside a section: bombs choke bombs, Deep Boom and Sub Drop each other, so do the rumble kicks and the techno bombs
        const auto pair = [](int first, int second) { Host h; std::vector<Note> n = {{0, first, 127}}; if (second) n.push_back({1, second, 1}); h.run(96000, n); return h; };
        struct C { int first, second; bool chokes; };
        for (const C& c : {C{kClassic, kClassic, true}, C{kClassic, 40, true}, C{87, 88, true}, C{kBoom, 49, true}, C{kRumble, 85, true}, C{43, 88, false}, C{kBoom, kRumble, false}, C{kClassic, kBoom, false}, C{kBoom, kClassic, false}, C{53, kTrailer, false}, C{kTrailer, kRevBomb, false}, C{90, 91, false}}) {
            const Host a = pair(c.first, 0), b = pair(c.first, c.second);
            const double was = a.db(B + 0.05, B + 0.3), is = b.db(B + 0.05, B + 0.3);
            TK_CHECK(c.chokes ? is < was - 10 : is > was - 3, "%s %s %s (%.1f to %.1f dB)", sound(soundForNote(c.second)).name, c.chokes ? "doesn't choke" : "chokes", sound(soundForNote(c.first)).name, was, is);
            if (c.chokes) TK_CHECK(tk::maxStep(b.L, 23900, 24600) < 0.05, "choking %s clicks (%.3f)", sound(soundForNote(c.first)).name, tk::maxStep(b.L, 23900, 24600));
        }
    }
    {   // a pending swell or riser is not choked by hits of its section, and the same note restarts it
        Host h; h.run(96000, {{0, kRevBomb, 127}, {2, kRevBomb, 127}});
        TK_CHECK(std::llabs(h.last() + 2 - 96000) <= 1, "restarted swell misses the bar");
        TK_CHECK(h.db(1.0, 1.05) < h.db(0.9, 0.95), "the restarted swell doesn't start over");
    }
    {   // velocity: louder, never quieter, and the curve's end points
        double last = -200;
        for (int v : {1, 20, 40, 64, 90, 110, 127}) {
            Host h; h.run(24000, {{0, kClassic, v}});
            const double l = h.db(0, 0.4);
            TK_CHECK(l > last + 0.5, "velocity %d is not louder (%.1f after %.1f)", v, l, last);
            last = l;
        }
        TK_CHECK(std::fabs(todb(velGain(1)) + 20) < 0.01 && velGain(127) == 1.0, "velocity curve");
        for (int v = 2; v < 128; ++v) TK_CHECK(velGain(v) > velGain(v - 1), "the velocity curve stands still at %d", v);
    }
    {   // TAIL and GATE
        Host d, t, g; t.set(P_TAIL, 0.4f); g.set(P_TAIL, 0.4f); g.set(P_GATE, 1);
        for (Host* h : {&d, &t, &g}) h->run(48000 * 2, {{0, kClassic, 127}});
        TK_CHECK(d.db(0.6, 1) > -60, "DESIGN tail is short");
        TK_CHECK(t.last() < 24010, "TAIL 1/4 rings until %.3f s", t.last() / 48000.0);
        TK_CHECK(g.last() < 48000 * 0.59 && g.db(0.4, 0.5) > t.db(0.4, 0.5) + 6, "GATE holds until TAIL, then cuts");
        Host k; k.set(P_TAIL, 0.2f); k.set(P_GATE, 1); k.run(48000, {{0, kRumble, 127}});
        TK_CHECK(k.db(0.4, 0.5) > -40, "TAIL must not touch the rumble kicks");
    }
    {   // rumble kick loop: every kick cuts the rumble before it, nothing piles up
        std::vector<Note> n; for (int i = 0; i < 16; ++i) n.push_back({(double)i, kRumble, 127});
        Host h; h.bpm = 145; h.run((size_t)(16 * 60 / 145.0 * 48000), n);
        TK_CHECK(tk::peakAbs(h.L) < 1.0, "rumble loop peaks at %.3f", tk::peakAbs(h.L));
    }
    {   // SPACE, VOLUME
        Host z; z.set(P_VOLUME, 0); z.core->prepare(48000, 512); z.run(24000, {{0, kClassic, 127}});
        TK_CHECK(z.peak() == 0, "VOLUME at 0 is not silent");
        Host s; s.set(P_SPACE, 0); s.core->prepare(48000, 512); s.run(96000, {{0, kClassic, 127}});
        Host d; d.run(96000, {{0, kClassic, 127}});
        TK_CHECK(s.db(1.2, 1.6) < d.db(1.2, 1.6) - 30 && s.db(0, 0.02) > d.db(0, 0.02) - 3, "SPACE at 0 must leave the dry hit");
    }
    {   // 300 notes at once: no crash, bounded, no NaN
        std::vector<Note> n; for (int i = 0; i < 300; ++i) n.push_back({i * 0.02, 36 + (i * 7) % 60, 127});
        Host h; h.run(48000 * 4, n);
        TK_CHECK(h.finite() && h.peak() < 40, "300 notes at once: peak %.1f", h.peak());
        h.run(48000 * 14, {});                                              // everything has died away: the next note is as if nothing had happened
        TK_CHECK(h.db(13, 14) < -140, "300 notes still ring 14 s later (%.0f dB)", h.db(13, 14));
        Host clean; const std::vector<Note> one = {{40, kBoom, 100}};
        clean.ppq = h.ppq = 40; h.run(48000, one); clean.run(48000, one);
        const double d = h.db(0, 1) - clean.db(0, 1);
        TK_CHECK(std::fabs(d) < 0.5, "after 300 notes a boom is %.2f dB off", d);
    }
}

// ================================================================== export
void exportSection() {
    // right after loading: nothing is rendered yet, but no sound may be missing, and every pass is the same
    std::vector<Note> n; double at = 0;
    for (int i = 0; i < numSounds(); ++i) if (sound(i).kind == K_HIT) { n.push_back({at, sound(i).note, 127}); at += 0.5; }
    const double hits = at;
    for (int i = 0; i < numSounds(); ++i) if (sound(i).kind != K_HIT) { at = std::ceil(at / 4) * 4; n.push_back({at, sound(i).note, 127}); at += 4; }
    Host a, b;
    a.set(P_LENGTH, 0); b.set(P_LENGTH, 0); b.block = 1024;
    const double sec = 0.5;
    a.run((size_t)((at + 2) * sec * 48000), n); b.run((size_t)((at + 2) * sec * 48000), n);
    TK_CHECK(maxDiff(a.L, b.L) < 2e-4 && maxDiff(a.R, b.R) < 2e-4, "two exports differ by %.6f", maxDiff(a.L, b.L));
    for (const Note& x : n) {
        const double t = x.ppq * sec;
        const double l = x.ppq < hits ? a.db(t, t + 0.3) : a.db(t + 4 * sec - 0.25, t + 4 * sec - (x.note == kVacuum ? 0.13 : 0));
        TK_CHECK(l > -35, "export: %s is missing (%.1f dB)", sound(soundForNote(x.note)).name, l);
    }
    // the same again in realtime once everything is ready: sample for sample, without a single allocation
    Host r(48000, false); r.set(P_LENGTH, 0);
    for (int i = 0; i < numSounds(); ++i) if (sound(i).kind == K_RISER) { r.engine().audition(sound(i).note, 1); r.run(256, {}); }       // risers are only rendered when somebody uses them
    TK_CHECK(r.engine().waitReady(60), "renders don't finish");
    r.core->reset(); r.ppq = 0; r.allocs = 0;
    r.run(a.L.size(), n);
    TK_CHECK(r.allocs == 0, "%lld allocations on the audio thread", r.allocs);
    TK_CHECK(maxDiff(a.L, r.L) < 1e-5 && maxDiff(a.R, r.R) < 1e-5, "realtime and export differ by %.6f", maxDiff(a.L, r.L));
    std::printf("  %d sounds in %.0f s: exports the same, realtime differs by %.1e\n", (int)n.size(), (double)a.L.size() / 48000, maxDiff(a.L, r.L));
    {   // macro automation in an export: each hit has the value of its moment
        Host h; h.onBlock = [](Host& x, size_t p) { x.set(P_DIRT, p < 24000 ? 0.f : 1.f); };
        h.run(48000, {{0, kClassic, 127}, {1, kClassic, 127}});
        Host lo; lo.set(P_DIRT, 0); lo.run(24000, {{0, kClassic, 127}});
        std::vector<float> first(h.L.begin(), h.L.begin() + 23000);
        TK_CHECK(maxDiff(first, lo.L) < 1e-6, "the first hit already has the later DIRT");
    }
    {   // a host that doesn't announce its export: once it is a second ahead, no hit is missing
        Host h(48000, false);
        std::vector<Note> m; for (int i = 0; i < 12; ++i) m.push_back({3.0 + i, i % 2 ? kBoom : kClassic, 127});
        h.onBlock = [](Host& x, size_t p) { if (p % 24064 == 0) x.set(P_SIZE, 0.2f + (float)(p / 24064 % 7) * 0.1f); };
        h.run(48000 * 8, m);
        for (const Note& x : m) TK_CHECK(h.db(x.ppq * 0.5, x.ppq * 0.5 + 0.05) > -40, "unannounced export: the hit at %.1f s is missing", x.ppq * 0.5);
    }
}

// The guess that a host exports without saying so, on a made-up clock. Seconds: audio per block, the host's own time between
// blocks, and the time a block takes
void exportGuessSection() {
    struct Sim {
        ExportGuess g; double now = 100, end = 100, audio = 0;
        bool block(double n, double idle, double work) { now = end + idle; const bool on = g.step(now, idle, n); end = now + work; audio += n; return on; }
    };
    {   // 30 s pulled at once, then live: also while every quarter note would render for 80 ms and the host catches up afterwards
        for (double render : {0.0, 0.08}) {
            Sim s; bool on = false; double due = 0, off = -1;
            for (int i = 0; i < 3000; ++i) on = s.block(0.01, 0.0001, 0.0001);
            TK_CHECK(on, "30 s at once are no export");
            due = s.end;
            for (int i = 0; i < 6000; ++i) {
                on = s.block(0.01, std::max(0.0, due - s.end), 0.0001 + (i % 25 == 0 ? render : 0)); due += 0.01;
                if (on) off = -1; else if (off < 0) off = i * 0.01;
            }
            TK_CHECK(off >= 0 && off < 1.3, "live playback still counts as an export %.2f s later (%g ms renders)", off, render * 1000);
            std::printf("  live again %.2f s after a burst (blocks that render for %g ms)\n", off, render * 1000);
        }
    }
    for (double fast : {0.00005, 0.02, 0.05}) {                              // an audio clock that runs fast, for 10 hours
        Sim s; bool on = false; for (int i = 0; i < 3600000; ++i) on = s.block(0.01, 0.0099 / (1 + fast), 0.0001) || on;
        TK_CHECK(!on, "a clock that is %g %% fast turns into an export", fast * 100);
    }
    {   // a host that works 200 ms ahead in bursts
        Sim s; bool on = false; for (int i = 0; i < 100000; ++i) on = s.block(0.01, i % 20 ? 0.0 : 0.198, 0.0001) || on;
        TK_CHECK(!on, "working ahead counts as an export");
    }
    for (double speed : {1.5, 20.0}) {                                       // exports with a 150 ms render twice per second of audio at 20x, none at 1.5x
        Sim s; double first = -1, lost = 0;
        for (int i = 0; i < 20000; ++i) { const bool on = s.block(0.01, 0.0099 / speed, 0.0001 + (speed > 2 && i % 50 == 0 ? 0.15 : 0)); if (on && first < 0) first = s.audio; if (!on && first >= 0) lost += 0.01; }
        TK_CHECK(first > 0 && first < (speed > 2 ? 1.5 : 5) && lost == 0, "an export at %g x: noticed after %.1f s, lost for %.2f s", speed, first, lost);
    }
}

// Renders made for an export must not stay behind in live playback
void afterExportSection() {
    Host h(48000, false);
    h.engine().waitReady(60); h.run(512, {});
    const auto hit = [&](int note, size_t n) { h.core->reset(); h.ppq = 0; h.run(n, {{0, note, 127}}); return h.L; };
    const int notes[] = {kBoom, kClassic, kRumble};
    std::vector<float> before[3];
    for (int k = 0; k < 3; ++k) before[k] = hit(notes[k], 36000);
    for (int p : {(int)P_KEY, (int)P_DARK, (int)P_SIZE, -1}) {               // -1: a faster passage
        const float v0 = p >= 0 ? h.core->param(p) : 0;
        h.core->setOffline(true);
        if (p >= 0) h.set(p, 0.9f); else h.bpm = 160;
        for (int k = 0; k < 3; ++k) { const auto x = hit(notes[k], 9600); if (p == P_KEY && k == 0) TK_CHECK(maxDiff(x, before[k]) > 0.05, "the export ignores KEY"); }
        if (p >= 0) h.set(p, v0); else h.bpm = 120;
        h.run(512, {});
        h.core->setOffline(false);
        h.engine().waitReady(60); h.run(512, {});                           // on a busy machine the workers may have caught one of these values
        for (int k = 0; k < 3; ++k) { const double d = maxDiff(hit(notes[k], 36000), before[k]); TK_CHECK(d == 0, "after an export with %s moving, %s differs by %.3f", p >= 0 ? h.core->info(p).name : "the tempo", sound(soundForNote(notes[k])).name, d); }
    }
}

// The tempo moves a little (a synced clock) or all the time (automation)
void tempoSection(int which) {
    struct Move { const char* name; double from, jitter, ramp; };
    static const Move mv[] = {{"steady", 140, 0, 0}, {"+-0.005 BPM", 140, 0.005, 0}, {"+-0.05 BPM", 140, 0.05, 0}, {"1 BPM/s", 140, 0, 1}, {"-6 BPM/s", 170, 0, -6}};
    const Move& m = mv[which];
    Host h(48000, false);
    h.engine().waitReady(60);
    Rng r(3);
    h.block = 512; h.set(P_LENGTH, 1 / 3.f); h.set(P_GATE, 1);              // two bars
    size_t land = 0;
    const double t0 = nowMs();
    h.onBlock = [&](Host& x, size_t p) { if (x.ppq < 8 - 1e-6) land = p + (size_t)std::llround((8 - x.ppq) * 60 / (x.bpm = m.from + m.jitter * r.bip() + m.ramp * (double)p / 48000) * 48000); x.pace(p, t0); };
    h.run(48000 * 9 / 2, {{0, kAir, 127}});
    const double first = (double)h.first(1e-5f) / 48000, off = (double)h.last(kQuiet) + 2 - (double)land;
    std::printf("  riser, %-12s starts %.2f s after its note, lands %.0f samples off\n", m.name, first, off);
    TK_CHECK(h.peak() > 0.05 && first >= 0 && first < 1.2, "%s: the riser starts after %.2f s", m.name, first);
    TK_CHECK(std::fabs(off) <= 48, "%s: the riser lands %.0f samples off", m.name, off);
    TK_CHECK(h.allocs == 0, "%lld allocations", h.allocs);
    if (m.ramp == 0) {   // and what follows the tempo is the version for this one
        h.onBlock = [&](Host& x, size_t) { x.bpm = m.from + m.jitter * r.bip(); sleepMs(2); };
        waitFor([&] { h.run(512, {}); return h.engine().status(soundForNote(kRumble)) == SoundStatus::Ready; }, 3000);
        h.run(48000 / 10, {});
        h.onBlock = nullptr; h.bpm = m.from; h.core->reset(); h.ppq = 0; h.run(24000, {{0, kRumble, 127}});
        Host o; o.bpm = m.from; o.run(24000, {{0, kRumble, 127}});
        TK_CHECK(maxDiff(h.L, o.L) < 0.05, "%s: the Rumble Kick is %.3f away from the one for this tempo", m.name, maxDiff(h.L, o.L));
    }
}

// ================================================================== realtime: the first seconds, and turning knobs
void realtimeSection() {
    {   // a fresh instance: the first sounds within about a second, the riser joins as soon as it is rendered and still lands
        const double t0 = nowMs();
        Host h(48000, false);
        h.set(P_LENGTH, 0); h.set(P_GATE, 1);
        waitFor([&] { return h.engine().status(soundForNote(kClassic)) == SoundStatus::Ready; }, 20000);
        std::printf("  Classic Bomb is playable %.0f ms after the plugin was created\n", nowMs() - t0);
        TK_CHECK(nowMs() - t0 < 3000, "the first sound takes %.0f ms", nowMs() - t0);
        TK_CHECK(h.engine().status(soundForNote(kAir)) == SoundStatus::OnDemand, "risers must wait until they are used");
        const double t1 = nowMs();
        h.onBlock = [&](Host& x, size_t p) { x.pace(p, t1); };
        h.run(48000 * 5 / 2, {{0, kAir, 127}});
        TK_CHECK(std::llabs(h.last(kQuiet) + 2 - 96000) <= 2, "a riser that was rendered late lands at %lld", h.last(kQuiet) + 2);
        std::printf("  a riser nobody had played before starts sounding %.0f ms after its note\n", (double)h.first(1e-6f) / 48.0);
        TK_CHECK(tk::maxStep(h.L) < 0.2, "the late riser clicks");
    }
    {   // a song that was just opened: the sounds it uses are there for the very first block
        Host s(48000, false); s.set(P_KEY, 9 / 11.f); s.run(64, {{0, kTrailer, 100}, {0, kRumble, 100}});
        const auto st = s.core->saveState();
        CraterCore c; c.prepare(48000, 512);
        const double t1 = nowMs(); c.loadState(st.data(), st.size()); const double ms = nowMs() - t1;
        TK_CHECK(c.engine().status(soundForNote(kTrailer)) == SoundStatus::Ready && c.engine().status(soundForNote(kRumble)) == SoundStatus::Ready, "a song's sounds aren't ready %.0f ms after loading", ms);
        TK_CHECK(ms < 1500, "loading blocks for %.0f ms", ms);
        const double t2 = nowMs();
        Host f(48000, false);                                                // a new instance: a hit on its first block
        const double took = nowMs() - t2;
        f.run(9600, {{0, kClassic, 127}});
        if (took > 950) std::printf("  (the machine is too busy: a new instance gave up waiting)\n");
        else TK_CHECK(f.first(1e-4f) >= 0 && f.first(1e-4f) < 48 * 32, "a new instance starts with silence (first sound at %lld)", f.first(1e-4f));
        std::printf("  a song with two sounds opens in %.0f ms\n", ms);
    }
    {   // a hit whose render comes 20 ms too late plays 20 ms late; much later it stays out
        int note = 0; for (int i = 0; i < numSounds(); ++i) if (sound(i).kind == K_HIT) note = sound(i).note;     // the last in the queue
        for (int ms : {20, 60}) {
            Host h(48000, false);
            const double at = h.ppq;
            h.run(48 * (size_t)ms, {{at, note, 127}});                       // in no time at all
            const bool missing = h.engine().status(soundForNote(note)) != SoundStatus::Ready;
            h.engine().waitReady(60);
            h.run(4800, {});
            if (!missing) std::printf("  (the render was there before the test)\n");
            else if (ms == 20) TK_CHECK(h.first(1e-4f) >= 0 && h.first(1e-4f) < 480, "a hit that is 20 ms late is dropped");
            else TK_CHECK(h.peak() == 0, "a hit plays 60 ms late");
        }
    }
    {   // turning a knob: renders follow, playing goes on, the old buffers are given back
        Host h(48000, false);
        h.engine().waitReady(60);
        h.run(512, {});                                                     // takes the renders over
        const size_t before = h.engine().memoryBytes();
        std::vector<Note> n; for (int i = 0; i < 40; ++i) n.push_back({i * 0.25, i % 2 ? kClassic : kRumble, 100});
        const double t0 = nowMs();
        h.onBlock = [&](Host& x, size_t p) { if (p / 256 % 8 == 0) { x.set(P_SIZE, 0.3f + 0.4f * (float)(p / 2048 % 11) / 11.f); x.set(P_KEY, (float)(p / 48000 % 12) / 11.f); } x.pace(p, t0); };
        h.allocs = 0;
        h.run(48000 * 5, n);
        TK_CHECK(h.allocs == 0, "%lld allocations while knobs move", h.allocs);
        TK_CHECK(h.finite() && h.db(1, 4) > -40, "sound stops while knobs move");
        h.onBlock = nullptr;
        h.set(P_SIZE, 0.5f); h.set(P_KEY, 2 / 11.f);
        TK_CHECK(h.engine().waitReady(60), "renders don't settle");
        h.run(512, {});
        TK_CHECK((double)h.engine().memoryBytes() < (double)before * 1.6 + 4e6, "memory grows: %zu -> %zu", before, h.engine().memoryBytes());
    }
}

// ================================================================== state and presets
void stateSection() {
    Host a;
    a.set(P_SIZE, 0.73f); a.set(P_KEY, 7 / 11.f); a.set(P_LENGTH, 1 / 3.f);
    a.run(1024, {{0, kAir, 100}, {0, kRumble, 100}});
    const std::string path = writeTestSnare("snare.wav", 44100, 24);
    a.core->dropSnare(path.c_str());
    waitFor([&] { return a.engine().snareStatus() != SnareStatus::Loading; }, 10000);
    TK_CHECK(a.engine().snareStatus() == SnareStatus::Yours, "the snare file is not loaded");
    const auto st = a.core->saveState();
    Host b;
    TK_CHECK(b.core->loadState(st.data(), st.size()), "loadState");
    for (int i = 0; i < kNumParams; ++i) TK_CHECK(b.core->param(i) == a.core->param(i), "parameter %d changed", i);
    TK_CHECK(b.engine().snarePath() == path, "the snare path is lost");
    TK_CHECK(b.engine().status(soundForNote(kAir)) != SoundStatus::OnDemand, "the used riser is forgotten");
    TK_CHECK(b.core->saveState() == st, "state is not stable");
    TK_CHECK(!a.core->dropSnare("nope/none.wav") && a.engine().snarePath() == path && a.engine().snareStatus() == SnareStatus::Yours, "an unreadable file replaces a good snare");
    // an export right after loading uses the file, not the SYNTH snare
    a.core->reset(); a.ppq = 0; a.run(24000, {{0, kClassic, 127}}); b.run(24000, {{0, kClassic, 127}});
    TK_CHECK(maxDiff(a.L, b.L) == 0, "export after loading uses another snare");
    Host s; s.set(P_SIZE, 0.73f); s.set(P_KEY, 7 / 11.f); s.run(24000, {{0, kClassic, 127}});
    TK_CHECK(maxDiff(s.L, b.L) > 0.01, "YOURS sounds like SYNTH");
    // the file is gone
    removeTestSnares();
    Host c; c.core->loadState(st.data(), st.size());
    TK_CHECK(c.core->saveState() == st, "a missing file changes the saved state");
    c.run(24000, {{0, kClassic, 127}});
    TK_CHECK(c.engine().snareStatus() == SnareStatus::Missing, "a missing file is not reported");
    TK_CHECK(c.engine().snarePath() == path && maxDiff(c.L, s.L) == 0, "missing file: SYNTH must play and the path must stay");
    // broken and old states
    Host d; const size_t params = 16 + 4 * kNumParams;
    TK_CHECK(d.core->loadState(st.data(), params) && d.engine().snarePath().empty(), "a state without extra data");
    d.core->loadState(st.data(), st.size());
    d.set(P_SIZE, 0.11f);
    for (size_t cut = params + 1; cut < st.size(); ++cut) TK_CHECK(!d.core->loadState(st.data(), cut), "a state cut at %d bytes is accepted", (int)cut);
    TK_CHECK(d.core->param(P_SIZE) == 0.11f && d.engine().snarePath() == path, "a damaged state changes something");
    auto more = st;                                                         // chunks of others around ours (the VST3 wrapper has one)
    const uint8_t foreign[12] = {'Z', 'V', 'T', 'L', 4, 0, 0, 0, 1, 0, 0, 0};
    more.insert(more.end(), foreign, foreign + 12);
    more.insert(more.begin() + (ptrdiff_t)params, foreign, foreign + 12);
    d.core->setExtraState(nullptr, 0);
    TK_CHECK(d.core->loadState(more.data(), more.size()) && d.engine().snarePath() == path, "foreign chunks hide the snare path");
    auto junk = std::vector<uint8_t>(st.begin(), st.begin() + (ptrdiff_t)params);  // bytes nobody knows behind the parameters: ignored, as always
    for (int k = 0; k < 20; ++k) { junk.push_back((uint8_t)(k * 37 + 1)); TK_CHECK(d.core->loadState(junk.data(), junk.size()), "a state with %d unknown bytes is rejected", k + 1); }
    Rng r(4);
    for (int i = 0; i < 300; ++i) { auto x = st; for (int k = 0; k < 4; ++k) x[params + r.next() % (x.size() - params)] = (uint8_t)r.next(); d.core->loadState(x.data(), x.size()); }
    for (int bits : {8, 16, 32}) { const auto f = loadSnareFile(writeTestSnare("b.wav", 96000, bits)); TK_CHECK(f && std::fabs(peakAbs(f->data) - 1) < 1e-4, "%d-bit file", bits); }
    TK_CHECK(!loadSnareFile("nope/none.wav") && !loadSnareFile(""), "bad paths");
    removeTestSnares();
}
void presetsSection() {
    Host h;
    h.set(P_KEY, 9 / 11.f); h.set(P_LENGTH, 1.f); h.set(P_SNARE, 1.f);
    h.run(256, {});
    for (int p = 0; p < h.core->numPrograms(); ++p) {
        h.core->loadProgram(p);
        TK_CHECK(h.core->param(P_KEY) == 9 / 11.f && h.core->param(P_LENGTH) == 1.f && h.core->param(P_SNARE) == 1.f, "preset %s changes KEY, LENGTH or SNARE", h.core->programName(p));
    }
    {   // the host sets the key and picks a preset before the audio runs
        CraterCore c; c.setParam(P_KEY, 9 / 11.f); c.setParam(P_LENGTH, 1.f); c.loadProgram(2);
        TK_CHECK(c.param(P_KEY) == 9 / 11.f && c.param(P_LENGTH) == 1.f, "a preset takes KEY or LENGTH back");
        CraterCore fresh; for (int i = 0; i < kNumParams; ++i) TK_CHECK(std::fabs(fresh.param(i) - fresh.info(i).defaultValue) < 1e-6f, "parameter %d of a new instance", i);
    }
    h.core->loadProgram(4);
    TK_CHECK(h.core->param(P_SUB) == 0.f && std::fabs(todb(levelKnob(h.core->param(P_SPACE))) + 4) < 0.05, "Layer: SUB off, SPACE -4 dB");
    // the knobs of two presets are never close, and no preset is much louder or quieter than the others
    for (int p = 0; p < kNumPresets; ++p) {
        for (int q = 0; q < p; ++q) { double d = 0; for (int i = 0; i < kNumParams; ++i) d = std::max(d, (double)std::fabs(kPresetTable[p][i] - kPresetTable[q][i])); TK_CHECK(d >= 0.3, "%s and %s are nearly the same", h.core->programName(p), h.core->programName(q)); }
        if (p == 4) continue;                                               // Layer: no lows
        double sum = 0, top = -99; int n = 0;
        for (int note : {kClassic, 39, kTrailer, 52, kRumble, 88}) {
            Host o; o.core->loadProgram(p); o.core->prepare(48000, 512); o.run(48000 * 3, {{0, note, 127}});
            St s(o.L.size()); std::copy(o.L.begin(), o.L.end(), s.L.begin()); std::copy(o.R.begin(), o.R.end(), s.R.begin());
            sum += maxShortTerm(s); top = std::max(top, todb(o.peak())); ++n;
        }
        std::printf("  %-10s %.1f LUFS short-term, peak %.1f dBFS\n", h.core->programName(p), sum / n, top);
        TK_CHECK(sum / n > -25 && sum / n < -17 && top < 0, "%s: %.1f LUFS, peak %.1f dBFS", h.core->programName(p), sum / n, top);
    }
    char b[32];
    for (int i = 0; i < kNumParams; ++i) for (int v = 0; v <= 20; ++v) { h.core->formatParam(i, (float)v / 20.f, b, sizeof b); TK_CHECK(b[0], "parameter %d has no text", i); }
}

// Every one-shot in every preset stays under the plugin's own ceiling at full velocity
void presetPeaks(int p) {
    double top = -99; const char* loudest = "";
    for (int i = 0; i < numSounds(); ++i) {
        const SoundDef& d = sound(i);
        if (d.kind == K_SWELL || d.kind == K_RISER) continue;
        Host o; o.core->loadProgram(p); o.core->prepare(48000, 512); o.run(48000 * 2, {{0, d.note, 127}});
        St s(o.L.size()); std::copy(o.L.begin(), o.L.end(), s.L.begin()); std::copy(o.R.begin(), o.R.end(), s.R.begin());
        const double tp = todb(truePeak(s));
        if (tp > top) { top = tp; loudest = d.name; }
        TK_CHECK(tp <= kCeilDb + 0.35, "%s, %s: true peak %.2f dBTP", CraterCore().programName(p), d.name, tp);
    }
    std::printf("  %-10s loudest: %s, %.2f dBTP\n", CraterCore().programName(p), loudest, top);
}

// ================================================================== many instances, many threads
void instancesSection() {
    {   // a voice still plays a render that a knob has replaced when the instance goes away: nothing may be left behind
        const int before = Engine::handlesAlive();
        for (int i = 0; i < 6; ++i) {
            Host h(48000, false);
            TK_CHECK(h.engine().waitReady(60), "instances starve");
            h.run(512, {{0, kTrailer, 120}, {0, kBoom, 120}});
            h.set(P_SIZE, 0.1f + 0.15f * (float)i);
            h.run(256, {});
            TK_CHECK(h.engine().waitReady(60), "instances starve");
            h.run(256, {});
        }
        TK_CHECK(Engine::handlesAlive() == before, "%d renders are never freed", Engine::handlesAlive() - before);
    }
    {   // 16 instances share their renders
        std::vector<std::unique_ptr<Host>> v;
        const double t0 = nowMs();
        for (int i = 0; i < 16; ++i) v.emplace_back(new Host(48000, false));
        for (auto& h : v) TK_CHECK(h->engine().waitReady(60), "instances starve");
        for (auto& h : v) h->run(256, {});
        size_t sum = 0; for (auto& h : v) sum += h->engine().memoryBytes();
        RenderPool* p = RenderPool::acquire();
        const size_t store = p->storeBytes();
        RenderPool::release();
        std::printf("  16 instances ready after %.0f ms; %.1f MB each, %.1f MB in total\n", nowMs() - t0, (double)sum / 16 / 1048576.0, (double)store / 1048576.0);
        TK_CHECK(store < sum / 8, "identical renders are not shared");
    }
    {   // destroyed at any moment: while it renders, loads, plays; the first 50 as fast as they come
        Rng r(77);
        double worst = 0, t = nowMs();
        for (int i = 0; i < 110; ++i) {
            Host* h = new Host(48000, false);
            h->set(P_KEY, (float)(i % 12) / 11.f); h->set(P_SIZE, (float)r.uni());
            if (i % 3 == 0) h->engine().setSnarePath("missing.wav");
            h->run(512, {{0, kClassic, 100}, {0, kAir, 100}});
            if (i >= 50) sleepMs((int)(r.next() % 40));
            const double t0 = nowMs();
            delete h;
            worst = std::max(worst, nowMs() - t0);
            if (i == 49) { std::printf("  50 instances made and destroyed in %.0f ms\n", nowMs() - t); }
        }
        std::printf("  the slowest destruction of 110 took %.0f ms\n", worst);
        TK_CHECK(worst < 500, "destroying takes %.0f ms", worst);
        std::vector<std::unique_ptr<Host>> v;                               // and 50 at once
        for (int i = 0; i < 50; ++i) { v.emplace_back(new Host(48000, false)); v.back()->set(P_KEY, (float)(i % 12) / 11.f); v.back()->run(64, {{0, kClassic, 100}}); }
        t = nowMs(); v.clear();
        TK_CHECK(nowMs() - t < 3000, "destroying 50 instances takes %.0f ms", nowMs() - t);
    }
}
// four hosts at once: an audio thread each, a GUI thread that turns everything, saves, loads and changes the snare
void stressSection() {
    const std::string snare = writeTestSnare("stress.wav", 48000, 16);
    gPoison = true;
    std::vector<std::thread> t;
    std::atomic<int> bad{0}, rounds{0};
    std::atomic<long long> allocs{0};
    const double end = nowMs() + 6000;
    for (int id = 0; id < 4; ++id) t.emplace_back([&, id] {
        Rng r(100 + (uint64_t)id);
        while (nowMs() < end) {
            Host h(id % 2 ? 44100 : 48000, false);
            std::atomic<bool> quit{false};
            std::thread gui([&] {
                Rng g(200 + (uint64_t)id);
                std::vector<uint8_t> st = h.core->saveState();
                while (!quit) {
                    h.core->setParam((int)(g.next() % kNumParams), (float)g.uni());
                    switch (g.next() % 12) {
                        case 0: st = h.core->saveState(); break;
                        case 1: h.core->loadState(st.data(), st.size()); break;
                        case 2: h.engine().setSnarePath(g.next() % 3 ? snare : "gone.wav"); break;
                        case 3: h.engine().audition(36 + (int)(g.next() % 60), 100); break;
                        case 4: h.core->loadProgram((int)(g.next() % kNumPresets)); break;
                        case 5: (void)h.engine().memoryBytes(); (void)h.engine().snarePath(); break;
                        default: break;
                    }
                    sleepMs((int)(g.next() % 6));
                }
            });
            const double t0 = nowMs();                                       // against the clock, like a sound card: a sleep per block lasts 1 ms here and 15 ms there
            h.onBlock = [&](Host& x, size_t p) { if (p % 4096 == 0) { x.bpm = 90 + r.uni() * 100; if (r.next() % 9 == 0) x.playing = !x.playing; } x.pace(p, t0); };
            std::vector<Note> n; for (int i = 0; i < 60; ++i) { const int k[5] = {kClassic, kBoom, kAir, kRevBomb, kRumble}; n.push_back({i * 0.15, k[r.next() % 5], 1 + (int)(r.next() % 127)}); }
            h.run((size_t)(48000 * (0.5 + r.uni() * 1.5)), n);
            allocs += h.allocs;
            if (!h.finite() || h.peak() > 50) ++bad;
            quit = true; gui.join(); ++rounds;
        }
    });
    for (auto& x : t) x.join();
    gPoison = false;
    removeTestSnares();
    TK_CHECK(!bad && !allocs, "%d of %d rounds with garbage in the output, %lld allocations on audio threads", bad.load(), rounds.load(), allocs.load());
    std::printf("  %d rounds\n", rounds.load());
}

// ================================================================== cost
void cpuSection() {
    for (double fs : {48000.0, 96000.0}) {
        std::vector<Note> n; for (int i = 0; i < 200; ++i) n.push_back({i * 0.125, i % 4 == 3 ? kRumble : i % 4 == 2 ? kBoom : i % 4 == 1 ? kClassic : kRevBomb, 90});
        Host h(fs); h.run((size_t)(fs * 4), n);
        double best = 1e9;
        for (int k = 0; k < 5; ++k) { h.core->reset(); h.ppq = 0; const tk::CpuTimer t; h.run((size_t)(fs * 8), n); best = std::min(best, t.seconds() / 8 * 100); }
        std::printf("  busy pattern at %g kHz: %.2f %% of one core\n", fs / 1000, best);
        TK_CHECK(best < 5, "a busy pattern takes %.1f %% of one core", best);
    }
}
void speedSection() {   // render times on one thread, best of 3, and the memory of a whole instance
    const Snapshot s;
    std::vector<double> best((size_t)numSounds() * 2, 1e9);
    size_t bytes = 0, risers = 0;
    for (int k = 0; k < 3; ++k) {
        bytes = risers = 0;
        irCacheTrim(0);
        for (int i = 0; i < numSounds(); ++i) for (int l = 0; l < 2; ++l) {
            const SoundDef& d = sound(i);
            if (l && d.vel != V_DRIVE && d.vel != V_PUMP) { best[(size_t)i * 2 + 1] = 0; continue; }
            const tk::CpuTimer t;
            const auto r = renderSound(makeKey(i, l != 0, s), nullptr);
            best[(size_t)(i * 2 + l)] = std::min(best[(size_t)(i * 2 + l)], t.seconds() * 1000);
            bytes += r->bytes(); if (d.kind == K_RISER) risers += r->bytes();
        }
    }
    double sum = 0, slow = 0; int which = 0;
    for (size_t i = 0; i < best.size(); ++i) { sum += best[i]; if (best[i] > slow) { slow = best[i]; which = (int)i / 2; } }
    std::printf("  all sounds with both layers: %.0f ms on one thread (slowest: %s, %.0f ms), %.1f MB, %.1f MB of it risers\n", sum, sound(which).name, slow, (double)bytes / 1048576.0, (double)risers / 1048576.0);
    TK_CHECK(sum < 6000, "rendering everything takes %.0f ms", sum);
    TK_CHECK(slow < 250, "%s takes %.0f ms", sound(which).name, slow);
    for (int i = 0; i < numSounds(); ++i) if (sound(i).kind == K_HIT) TK_CHECK(best[(size_t)i * 2] < 150, "%s takes %.0f ms", sound(i).name, best[(size_t)i * 2]);
    TK_CHECK((double)(bytes - risers) < 80.0 * 1048576 && (double)bytes < 95.0 * 1048576, "renders take %.1f MB", (double)bytes / 1048576.0);
}
} // namespace
} // namespace crater_test

int main(int argc, char** argv) {
    using namespace crater_test;
    tk::init(argc, argv);
    soundSections();
    technoSections();
    if (tk::section("land-swells")) landingSwells();
    if (tk::section("land-risers")) landingRisers();
    if (tk::section("transport")) transportSection();
    if (tk::section("blocks")) blocksSection();
    if (tk::section("voices")) voicesSection();
    if (tk::section("export")) exportSection();
    if (tk::section("export-guess")) exportGuessSection();
    if (tk::section("after-export")) afterExportSection();
    if (tk::section("tempo", 5)) { for (int i = 0; i < 5; ++i) if (tk::mine(i)) tempoSection(i); }
    if (tk::section("realtime")) realtimeSection();
    if (tk::section("state")) stateSection();
    if (tk::section("presets")) presetsSection();
    if (tk::section("preset-peaks", kNumPresets)) for (int p = 0; p < kNumPresets; ++p) if (tk::mine(p)) presetPeaks(p);
    if (tk::section("instances")) instancesSection();
    if (tk::section("stress")) stressSection();
    guiSections();
    if (tk::section("cpu", 1, tk::Exclusive)) cpuSection();
    if (tk::section("speed", 1, tk::Exclusive)) speedSection();
    return tk::finish("Crater");
}
