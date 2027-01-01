#pragma once
// CRATER recipe interface: what a sound is, what it may read, what it returns. One source file per section fills a
// SoundDef table (crater_bombs.cpp, crater_impacts.cpp, ...).
//
// A recipe is a pure function of its RenderCtx: same macros, same samples. It runs on a render thread (or, during an
// offline export, on the host's thread), at 48 kHz, for velocity 127. It never sets its own output level: the
// renderer measures dry + wet and applies ONE static gain per sound.
#include "crater_dsp.h"

namespace crater {

// ------------------------------------------------------------------ what a recipe reads
struct Macros {
    double size = 0.5, dark = 0.5, dirt = 0.5, pump = 0.5;   // 0..1 in steps of 0.01; 0.5 = as designed
    int key = 2;                                             // 0 = C ... 11 = B
    bool sub = true;                                         // false: leave sub layers out (the renderer adds the 120 Hz high-pass)
    double bpm = 120.0;                                      // only meaningful with D_TEMPO
    int bars = 4;                                            // LENGTH, risers only (D_LENGTH)
    double bpb = 4.0;                                        // beats (quarter notes) per bar, with D_TEMPO
    double beat() const { return 60.0 / bpm; }
};
struct RenderCtx {
    Macros m;                    // DIRT is already 30 % lower in the soft velocity layer
    bool soft = false;           // rendering the soft velocity layer (V_DRIVE, V_PUMP): use crackDb() on the transient layer
    const St* snare = nullptr;   // the snare source (SYNTH or YOURS), peak 1; set when the sound has D_SNARE
    bool synthSnare = false;     // that source is SYNTH: its hit is drier and more peaked than a recording
    Cancel cancel;
    double crackDb() const { return soft ? -6.0 : 0.0; }
    void check() const { cancel.check(); }                   // call between heavy steps: leaves the render when it is outdated
};

// ------------------------------------------------------------------ what it returns
struct RenderOut {
    St dry, wet;                 // SPACE scales wet at playback; dry + wet is the designed sound. Swells use only dry
    size_t land = 0;             // risers: the sample of the bar line. Everything of dry lies before it, the hangover is in wet
    size_t stop = 0;             // risers: where the build ends if that is before the land (Vacuum's gap); 0 = land
    // Swells: dry is the FORWARD tail (sample 0 = the sample just before the bar line). It is reversed, fitted to the
    // time the note has and levelled at playback with this curve: startDb * (1 - u)^exp.
    double swellDb = -36.0, swellExp = 1.15, swellBoostDb = 6.0;
};
using RenderFn = void (*)(const RenderCtx&, RenderOut&);

// ------------------------------------------------------------------ the sound table
enum Section : uint8_t { S_BOMBS, S_IMPACTS, S_RISERS, S_SWELLS, S_TECHNO, kSections };
enum Kind : uint8_t { K_HIT, K_RISER, K_SWELL };
enum Choke : uint8_t { CH_SELF, CH_BOMB, CH_LOW };           // section-local; a note always chokes its own previous voice
enum Vel : uint8_t {
    V_DRIVE,   // 2 rendered layers (soft / hard) + level
    V_PUMP,    // same, for the rumble kicks
    V_SIZE,    // level, and less wet at low velocity
    V_GAIN,    // level and a slight tilt
    V_SWELL,   // level
    V_RISE     // level, and a darker arrival at low velocity
};
// What a render depends on. Only a change of one of these re-renders the sound. SUB is always included.
enum Dep : uint32_t {
    D_SIZE = 1, D_DARK = 2, D_DIRT = 4, D_PUMP = 8, D_KEY = 16, D_SNARE = 32,
    D_TEMPO = 64,                                            // also beats per bar
    D_LENGTH = 128
};
enum Flag : uint32_t {
    F_NO_TAIL = 1,        // TAIL and GATE don't apply (rumble kicks)
    F_FIXED = 2,          // no micro-variation on repeats
    F_PEAK = 4,           // level = true peak at -1.2 dBTP (techno), instead of the section's loudness
    F_RAW = 8,            // the recipe sets its own final level (frozen rumble bus)
    F_GRIT = 16           // DIRT above 50 also adds grit() to the finished sound: for recipes whose own drive only makes it denser
};
struct SoundDef {
    uint8_t note;                // MIDI note
    const char* name;            // at most 16 characters (GUI readout)
    const char* desc;            // one line, for tooltips
    Section section;
    Kind kind;
    Choke choke;
    Vel vel;
    uint32_t deps, flags;
    double gateBeats;            // > 0: cut at this many beats even without GATE while TAIL is DESIGN (Gated Bomb)
    double maxSec;               // swells: the longest swell (the rendered tail is at least this long)
    int partner;                 // swells: the note of the hit to play with it (shown in the GUI), 0 = none
    RenderFn render;
};
struct SoundTable { const SoundDef* defs; int count; };
SoundTable bombSounds();
SoundTable impactSounds();
SoundTable riserSounds();
SoundTable swellSounds();
SoundTable technoSounds();
St drumSnare(int key, bool soft);            // the SYNTH snare (crater_bombs.cpp); recipes get it as RenderCtx::snare

constexpr int kFirstNote = 36, kNumNotes = 60, kMaxSounds = 60;
int numSounds();                            // all sections, in note order
const SoundDef& sound(int index);           // 0 .. numSounds() - 1
int soundForNote(int note);                 // index, or -1

// ------------------------------------------------------------------ macro helpers
inline double sizeMul(const Macros& m) { return m.size < 0.5 ? 0.4 + 1.2 * m.size : 1.0 + 2.0 * (m.size - 0.5); }   // x0.4 .. 1 .. 2 on an RT
// KEY root inside [lo, hi) Hz; hi >= 2 * lo
inline double keyIn(const Macros& m, double lo, double hi) { double f = midiHz(24 + m.key); while (f < lo) f *= 2.0; while (f >= hi) f *= 0.5; return f; }

} // namespace crater
