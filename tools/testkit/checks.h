#pragma once
// Audio checks that every plugin has to pass, whatever it does. Each function builds its own cores with
// createPluginCore(), prints what it measured, applies the limits below with TK_CHECK and returns the numbers.
//
// They run without any work in the plugin: CMake builds out/<Name>/tests/<Name>_check from common_main.cpp, which
// calls commonChecks(). Where a plugin breaks a rule on purpose (a tape machine hisses, a boost is louder), add
// plugins/<name>/tests/common_checks.cpp with
//     #include "checks.h"
//     void tkConfigure(tk::CheckOpts& o) { o.lim.loudnessDb = 12;  /* boost in front of the amp: +9 dB is the job */ }
// and give the reason in a comment. The functions can also be called from the plugin's own test.
#include <functional>
#include <string>
#include <vector>
#include "testkit.h"

namespace tk {

struct CheckLimits {
    // after bad input the level is back within this many dB of an undisturbed run (6 s later; instruments x 2.5)
    double recoverDb = 1.0;
    // block sizes: difference to the 256-sample run relative to the signal (-60 dB is inaudible under the signal
    // itself), or, where random modulation makes the samples differ, the same level and tone
    double blockResidualDb = -60.0, blockLevelDb = 0.3, blockBandDb = 1.5;
    // level against 48 kHz: total, and per octave band 62 Hz .. 8 kHz (bands within 40 dB of the loudest)
    double rateLevelDb = 1.0, rateBandDb = 3.0;
    // a click = a > 5 kHz burst right after the jump louder than clickDbfs AND clickExcessDb above what the sound
    // has there anyway before and after. (Test tone -12 dBFS; an unsmoothed gain step gives -15 .. -30 dBFS, a
    // 5-10 ms ramp stays below -80 dBFS.)
    double clickDbfs = -50.0, clickExcessDb = 12.0;
    // effects: |K-weighted level out - in| on guitar; instruments: spread of the patches on one
    // chord (momentary maximum; wide, because basses, hits and risers all get that chord)
    double loudnessDb = 4.0, patchSpreadDb = 18.0;
    // energy at the exact frequencies where harmonics above fs/2 fold back to, relative to the output
    double aliasDbc = -50.0;
    double dcDbfs = -50.0;
    // (L+R)/2 against the channels: uncorrelated sides lose 3 dB, more means cancellation. balance = |L - R| level.
    // Effects: balanceDb. Instruments: chordBalanceDb for one held chord, and phraseBalanceDb over that chord and eight
    // short ones (raise chordBalanceDb where the first repeat of a ping-pong decides the held chord)
    double monoLossDb = -4.5, balanceDb = 3.0, chordBalanceDb = 3.0, phraseBalanceDb = 2.0;
    // silence: below tailDbfs within tailSeconds after the input / the notes stop
    double tailDbfs = -90.0, tailSeconds = 30.0;
    // CPU per second in the tail against the CPU while playing (denormals cost 5 .. 100x)
    double tailCpuRatio = 2.5;
    double idleCpuPercent = 2.0;
    // loudest peak while another thread turns every knob at random (raise it where a steady setting is that loud)
    double racePeakDbfs = 18.06;
};

struct CheckOpts {
    double fs = 48000.0;
    std::vector<int> programs;                      // programs to use where a check does not take all of them (empty: a few, spread out)
    std::vector<int> notes = {45, 52, 57};          // what an instrument plays
    std::function<void(PluginCore*)> setup;         // after every loadProgram(): extra settings
    std::vector<int> skipParams, skipPrograms;      // left out of the zipper / the per-program checks
    std::function<void(PluginCore*)> settled;       // called after a change of settings: waits for work in the background
    std::vector<int> turnNotes;                     // the two "turn" checks: other notes than `notes`
    std::function<void(PluginCore*, int)> turnSetup;    // settings without which parameter i does nothing
    std::vector<int> skipTurn;                      // and parameters that are not the same sound when turned later, or that do nothing
    bool full = false;                              // "turn" checks with every program (--full; takes long)
    std::string skip;                               // names of common checks that do not apply: "alias,tail"
    bool report = false;                            // measure and print only, never fail
    CheckLimits lim;
};

struct HostileResult { int cases = 0, bad = 0; double worstRecoverDb = 0; };
struct BlockResult { double worstResidualDb = -300; int worstBlock = 0, worstProgram = 0; double worstLevelDb = 0, worstBandDb = 0; };
struct RateResult { double worstLevelDb = 0, worstBandDb = 0, worstRate = 0; bool finite = true; };
struct ClickPoint { int index = 0; double dbfs = -200, excessDb = -200; bool click = false; };   // index: param or program
struct ClickResult { std::vector<ClickPoint> points; int clicks = 0; };
struct LoudnessResult { double lo = 1e9, hi = -1e9; std::vector<double> db; };    // effects: out - in; instruments: LUFS
struct AliasResult { double worstDbc = -300, atHz = 0, worstInharmonicDbc = -300; };
struct DcResult { double worstDbfs = -300; int program = 0; };
struct StereoResult { double worstMonoLossDb = 0, worstBalanceDb = 0, worstCorrelation = 1; };
struct AllocResult { long long allocations = 0; size_t firstSize = 0; };
struct TailResult { double worstSeconds = 0, worstEndDbfs = -300, worstCpuRatio = 0; };
struct IdleResult { double worstPercent = 0, playingPercent = 0; };
struct TurnResult { int cases = 0, bad = 0, untested = 0; };
struct RaceResult { long long edits = 0, blocks = 0; bool finite = true; double peak = 0; };

HostileResult hostileInput(const CheckOpts& o = {});        // NaN, Inf, 1e30, denormals, DC, broken transport, MIDI floods
BlockResult blockInvariance(const CheckOpts& o = {});       // blocks 1, 7, 64, 511, 4096 and mixed vs 256
RateResult rateSweep(const CheckOpts& o = {});              // 44.1 .. 192 kHz against 48 kHz; 22.05 and 384 kHz stay finite
ClickResult automationZipper(const CheckOpts& o = {});      // every parameter jumps 0 <-> 1 while a tone plays
TurnResult turnWhilePlaying(const CheckOpts& o = {});      // every parameter turned while it plays = the same value set before prepare()
TurnResult presetWhilePlaying(const CheckOpts& o = {});    // the same for presets and for loadState()
ClickResult presetSwitchClick(const CheckOpts& o = {});     // program p -> p + 1 while a tone plays
LoudnessResult bypassLoudness(const CheckOpts& o = {});     // K-weighted (ITU-R BS.1770)
AliasResult aliasReport(const CheckOpts& o = {});           // high sine (effects) / high note (instruments, report only)
DcResult dcOffset(const CheckOpts& o = {});
StereoResult stereoCheck(const CheckOpts& o = {});
AllocResult processAllocates(const CheckOpts& o = {});      // no operator new / delete inside process()
TailResult tailDecays(const CheckOpts& o = {});
IdleResult idleCpu(const CheckOpts& o = {});                // run it in an Exclusive section
RaceResult threadRace(const CheckOpts& o = {});             // params, programs, state and GUI frames from a second thread

// all of the above, each in its own section "common.<name>" (split up where it has many items)
void commonChecks(const CheckOpts& o = {});

// ---- building blocks
// allocations (operator new / delete, this thread) while an AllocGuard lives
struct AllocGuard { AllocGuard(); ~AllocGuard(); AllocGuard(const AllocGuard&) = delete; long long count() const; size_t firstSize() const; };
// K-weighted level in LUFS: integrated without gating, or the loudest 400 ms window
double lufs(const std::vector<float>& L, const std::vector<float>& R, double fs, size_t start = 0, size_t end = (size_t)-1);
double lufsMomentaryMax(const std::vector<float>& L, const std::vector<float>& R, double fs);
// repeating palm-muted-to-open power chords on E2 (peak about -6 dBFS): the same analog signal at every rate
std::vector<float> guitar(double fs, size_t n);

} // namespace tk

// optional, per plugin: plugins/<name>/tests/common_checks.cpp
void tkConfigure(tk::CheckOpts& o);
