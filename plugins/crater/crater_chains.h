#pragma once
// CRATER shared chains: the bomb chain, the riser chain (2.9.3) and swell helpers (2.9.4).
// No compressor, duck or limiter anywhere.
#include <functional>

#include "crater_recipes.h"

namespace crater {

// ================================================================== bomb chain
// A recipe changes only what makes its bomb different.
struct Bomb {
    uint64_t seed = 1;
    // dry snare
    double preDriveDb = 0;                         // tanh pre-drive of the source (Cannon)
    double stickDb = -6;                           // stick layer: first 20 ms of the source above 1.5 kHz
    const St* stickSrc = nullptr;                  // the unpitched source for the stick; default: the source itself
    int notches = 3;                               // strongest source modes (120-800 Hz) softened in the ring and the room send
    double ringNotchDb = -15, roomNotchDb = -15;
    double ringLp = 9000;                          // low-pass of the ring after the attack (crossfade 60 -> 160 ms)
    double attackBoostDb = 2;                      // fixed envelope: +2 dB for 20 ms, back to 0 by 45 ms
    // room
    double roomRt = 1.0, roomDb = -8, roomLp = 8000;
    // hall
    double hallRt = 6.5, hallPreMs = 10, hallAttMs = 20, hallDb = -9, hallLowMul = 0.8, hallHiMul = 0.45, hallCoh = 0.45, hallModDb = 1.5;
    double sendHp = 110; int sendHpOrder = 2;
    double erDb = -9;
    double lpStart = 0, lpEnd = 0, lpTime = 1.2;   // tail low-pass start / end (Hz) and time (s); 0 = 8 -> 2.2 kHz, both follow DARK
    int hallNotches = 6; double notchLo = 60, notchHi = 2000, notchDb = -7.5;
    double hall700Db = -1.5;
    double hallFlatDb = 0;                         // > 0: a third-octave band of the return may stick out this much (dB); more is
                                                   // cut by a static bell. Keeps a snare's own pitch from singing through the hall
    double airDb = -8, airRt = 0.9;
    double octDb = -14, octIn0 = 0.02, octIn1 = 0.12, octSendSec = 0.3;
    double driftDb = 1.5, driftHz = 0.12;
    double tailKnee = 2.0, tailExtraDbS = 6;       // extra decay after the knee
    double gateSec = 0, gateRelMs = 40;            // designed gate (cuts dry and wet)
    // post
    double midDriveDb = 6, hiDriveDb = 3, snapDb = 4, clipDb = 4;
    double eq300 = -2, eq3k2 = -2;
    bool hp40 = true;
    double monoHz = 200;
    std::function<void(St&)> preRoom;              // edits the dry snare in place (extra layers): they also feed room and hall
    std::function<void(St&)> postRoom;             // adds layers to the (empty) buffer it gets: they join the dry part and feed only
                                                   // the hall. The snare + room bus peaks at about 1; it is normalised again after
    std::function<double(double)> hallGain;        // designed gain shape of the hall over time (Pump Bomb)
};
// Renders the whole bomb into out.dry / out.wet.
void renderBomb(const RenderCtx& c, const St& src, const Bomb& b, RenderOut& out);
// Only the hall return of that bomb (the source of a reversed swell), mono below monoHz.
St bombHall(const RenderCtx& c, const St& src, const Bomb& b);
// The snare varisped about 9 semitones down so that its fundamental lands on the KEY root or fifth (Cannon, Delay Swell)
St cannonSource(const RenderCtx& c);

// ================================================================== DIRT above 50 (F_GRIT)
// An octave fuzz: what 350 Hz - 4 kHz gives on a static even curve (v^2 / (v^2 + c^2)), from 1.5 to 8.5 kHz, added to the
// sound. Hit and tail get brighter and rougher, far down in the tail it lets go. amount: 0 (DIRT 50) .. 1 (DIRT 100).
// tonal: a wider bend for sounds that live on a low note; the narrow one crackles there
void grit(RenderOut& o, double amount, bool tonal, const Cancel& cancel);

// ================================================================== riser chain
struct Riser {
    uint64_t seed = 1;
    double gainDb = 27, gainExp = 1.6, lastStageDb = 8;            // level curve: -gainDb -> -lastStageDb, then the last beat to 0 dB
    double hpLo = 80, hpHi = 250;                                  // rises over the last 25 %
    double sideStart = -24, sideEnd = -4, sideExp = 1.5;           // S/M, mono -> wide
    double hallRt = 2.5, hallLp = 2000, hallHp = 150, sendStart = -6, sendEnd = -14;
    double satMix = 0.25;
    double monoWin = 0.025; bool monotone = true;
    bool flatten = false;                                          // tonal risers: even out the source level first
    double gapBeats = 0, closeBeats = 0;                           // Vacuum: silent gap before the land; LP closing before the stop
    double hangRt = 0, hangHp = 0, hangLp = 0;                     // tonal risers: shorter, band-limited hangover
    double minSlopeDb = 0.5;
    bool modIsFilter = false;                                      // mod is played as a low-pass dip instead of a gain dip
    double subDb = -12;                                            // level of the sub layer re the dry peak
    double stopMs = 4;                                             // fade before the stop
    double dipFloor = 2000, dipRise = 5;                           // modIsFilter: the dip never closes below dipFloor * dipRise^u Hz
};
struct RiserTime {                                                 // sample <-> musical time of a riser
    size_t n; double beat, beats, sec;
    explicit RiserTime(const Macros& m) : beat(60.0 / m.bpm), beats(m.bars * m.bpb) { n = (size_t)std::llround(beats * beat * FS); sec = (double)n / FS; }
    double u(double t) const { return clamp01(t / sec); }          // 0 .. 1 across the riser
    double beatsLeft(double t) const { return std::max(0.0, (sec - t) / beat); }
};
// layers: the recipe's sound over RiserTime::n samples, any level. mod(t): rhythmic gain. sub: mono layer (inverted subs).
void renderRiser(const RenderCtx& c, St layers, const Riser& r, RenderOut& out, const std::function<double(double)>& mod = nullptr, const Buf* sub = nullptr);
double riserSize(const Macros& m);
// The tempo-locked gesture of the noise risers: dips on 1/4, 1/8, then 1/16 notes over the last 2 bars (use with modIsFilter)
std::function<double(double)> gridGesture(const RiserTime& t, double bpb, double gapBeats = 0, double depth0 = 3, double depth1 = 6);

// ================================================================== swells
// The tail from its loudest 20 ms on (never the build-up before it), then `skip` seconds further
St fromPeak(const St& wet, double skip = 0, double minSkip = 0.03, double searchTo = 1.2);

} // namespace crater
