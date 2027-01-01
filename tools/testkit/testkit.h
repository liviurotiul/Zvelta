#pragma once
// Tiny test kit for plugin DSP/GUI tests that link the PluginCore directly (Windows and Linux).
// Checks that every plugin should pass (hostile input, zipper noise, block sizes...) are in checks.h.
//
// SECTIONS: a test main() is a list of named, independent parts. scripts/test.py runs the parts of all
// plugins in parallel; started by hand, the test still runs everything in order.
//
//   int main(int argc, char** argv) {
//       tk::init(argc, argv);                          // reads --only / --shard / --list
//       ... create the core (cheap: this runs in every process) ...
//       if (tk::section("state")) { ... }              // one unit of work
//       if (tk::section("pitch", kNumPatches)) {       // kNumPatches independent items: may be split up
//           for (int p = 0; p < kNumPatches; ++p) {
//               if (!tk::mine(p)) continue;            // another process does this one
//               ...
//           }
//           if (tk::once()) { ... }                    // the part that is not per item
//           tk::tallySum("patches that are too dark", dark, 3);   // a limit on the total over all items
//       }
//       if (tk::section("cpu", 1, tk::Exclusive)) { ... }  // benchmarks: never next to other benchmarks
//       return tk::finish("Name");
//   }
//
// Rules: a section must not depend on what an earlier one left behind (set the program, sample rate and
// test hooks it needs, restore what it changes). Use tk::mine() only in sections that declare their items.
// Totals, averages and spreads over all items need tallySum()/tallySpread(): a shard sees only its share.
//   --list            print the sections, run nothing        --only a,b      run these sections only
//   --shard i/n       run part i (1..n) of n                 (environment: TK_ONLY, TK_SHARD, TK_LIST=1)
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include "core/plugin_core.h"

namespace tk {

extern int failures;
extern long long checks;      // TK_CHECKs evaluated so far

#define TK_CHECK(cond, ...)                                    \
    do {                                                       \
        ++tk::checks;                                          \
        if (!(cond)) {                                         \
            std::printf("  FAIL (%s:%d): ", __FILE__, __LINE__); \
            std::printf(__VA_ARGS__);                          \
            std::printf("\n");                                 \
            ++tk::failures;                                    \
        }                                                      \
    } while (0)

// ---------------------------------------------------------------- sections and sharding
enum SectionFlags { Normal = 0, Exclusive = 1 };   // Exclusive: CPU benchmark, serialised machine-wide

void init(int argc, char** argv);   // optional: without it only the TK_* environment variables are read

namespace detail {
// scripts/test.py looks for this text in the binary: it is only there when a test uses sections
inline const char* sectionMarker() { return "@@tk-sections-v1@@"; }
bool enterSection(const char* name, int items, int flags, const char* marker);
}
// true if this process has to run the section. It ends at the next section() call or at finish().
// name: [A-Za-z0-9_.-]. items > 1: number of independent items, handed out with mine().
inline bool section(const char* name, int items = 1, int flags = Normal) {
    return detail::enterSection(name, items, flags, detail::sectionMarker());
}
bool mine(int item);        // does this process run item `item` of the current section?
bool once();                // true in exactly one of the processes that share the current section
// While one lives, mine() and once() say yes to everything: for helpers that hand out items themselves but are
// called for one item of an outer loop.
struct WholeItems { WholeItems(); ~WholeItems(); WholeItems(const WholeItems&) = delete; };
// Limits on values that build up over all items. Alone they are a normal check; when the section is
// split up the parts report their share and test.py checks the total.
void tallySum(const char* what, double value, double maxTotal);
void tallySpread(const char* what, double lo, double hi, double maxSpread);   // lo > hi: no item seen here

// ---------------------------------------------------------------- CPU time
double now();   // wall clock, seconds (steady)
// CPU seconds this thread used since start(): unlike wall time it does not count other processes' work.
class CpuTimer {
public:
    CpuTimer() { start(); }
    void start();
    double seconds() const;
private:
    double wall_ = 0;
    unsigned long long cyc_ = 0, tsc_ = 0;
};
// Held during a measurement: only one benchmark runs on the machine at a time (named mutex / flock), at raised
// priority. Re-entrant; an Exclusive section holds it for its whole length.
struct BenchLock { BenchLock(); ~BenchLock(); BenchLock(const BenchLock&) = delete; };

// ---------------------------------------------------------------- measuring
// magnitude (dBFS-ish, sine amplitude 1 -> 0 dB) of frequency f in x[start..]
double toneDb(const std::vector<float>& x, size_t start, double f, double fs);
double rmsDb(const std::vector<float>& x, size_t start, size_t end);
bool allFinite(const std::vector<float>& x);

// run a mono signal through the core in blocks (same signal on L/R); returns left output
std::vector<float> run(PluginCore* core, const std::vector<float>& in, int block = 256, std::vector<float>* right = nullptr);

// % of one core needed for realtime stereo processing at fs (thread CPU time over the whole run, including the
// ~3 sin() per sample of the test signal). bench() below is the more exact one for new tests.
double benchPercent(PluginCore* core, double fs, double seconds, int block = 256);

// % of one core, the best of `runs` short runs of `seconds` audio: other load only ever adds time, so the
// smallest value is the closest to the truth. The input (effects: guitar-like tone, prepared outside the
// timed loop; instruments: `notes` held at velocity 100) continues from one run to the next.
double bench(PluginCore* core, double fs, const std::vector<int>& notes = {}, int block = 256, int runs = 6, double seconds = 0.5);

// render the editor (if any) and save as BMP, or as PNG when the path ends in ".png"
// tooltip = false: hover only (knob active state + readout), no tooltip box
bool screenshot(PluginCore* core, const char* path, int hoverX = -1, int hoverY = -1, bool tooltip = true);
// Shared knob grid check: no two knob hit boxes or footprints overlap, every
// footprint lies inside gui::layout::kKnobArea, params 0..min(9, numParams-1) have exactly one knob each,
// labels and values (sampled over the whole range) fit the knob size. Prints each problem; returns the count.
int checkKnobLayout(PluginCore* core);
// every knob (and any editor area) with a ParamInfo::help shows a tooltip: returns number of knobs WITHOUT help text
int knobsWithoutHelp(PluginCore* core);

// ---- instruments
inline MidiEvent noteOn(int offset, int note, int vel = 100, int ch = 0) { return MidiEvent{offset, (uint8_t)(0x90 | ch), (uint8_t)note, (uint8_t)vel, 0}; }
inline MidiEvent noteOff(int offset, int note, int ch = 0) { return MidiEvent{offset, (uint8_t)(0x80 | ch), (uint8_t)note, 0, 0}; }
inline MidiEvent cc(int offset, int num, int val, int ch = 0) { return MidiEvent{offset, (uint8_t)(0xB0 | ch), (uint8_t)num, (uint8_t)val, 0}; }
// bend -1..+1
MidiEvent pitchBend(int offset, float bend, int ch = 0);

// Render an instrument: events use ABSOLUTE sample offsets (any order); they are split per block
// exactly like the wrappers do. Silent input. Returns left, fills right if given.
// If bpm > 0 the core sees a playing transport starting at ppq 0 (fs is needed for ppq).
std::vector<float> runSynth(PluginCore* core, std::vector<MidiEvent> events, size_t numSamples, int block = 256,
                            std::vector<float>* right = nullptr, double bpm = 0.0, double fs = 48000.0);

// % of one core for realtime: holds the given notes (velocity 100) for the whole run.
double benchSynth(PluginCore* core, double fs, double seconds, const std::vector<int>& notes, int block = 256);

// strongest spectral peak frequency (Hz) in x[start, start+len) (Hann window, zero padded x4,
// parabolic interpolation), searched in [fmin, fmax].
double peakFreq(const std::vector<float>& x, size_t start, size_t len, double fs, double fmin = 20.0, double fmax = 20000.0);
// fundamental estimate (YIN-style CMNDF; robust for rich waveforms), Hz
double pitchAutocorr(const std::vector<float>& x, size_t start, size_t len, double fs, double fmin = 25.0, double fmax = 2000.0);
// largest absolute sample-to-sample difference in x[start,end) (click detector)
double maxStep(const std::vector<float>& x, size_t start = 0, size_t end = (size_t)-1);
double peakAbs(const std::vector<float>& x, size_t start = 0, size_t end = (size_t)-1);

// RGB image writers (px: 0x00RRGGBB, top row first)
bool writePng(const char* path, const uint32_t* px, int w, int h);
bool writeBmp(const char* path, const uint32_t* px, int w, int h);
void makeParentDirs(const char* path);

// 24-bit stereo WAV (creates parent dirs as needed)
bool writeWav(const char* path, const std::vector<float>& L, const std::vector<float>& R, double fs);

// prints the summary (also the machine readable "@tk {json}" lines) and returns the exit code of main()
int finish(const char* name);

} // namespace tk
