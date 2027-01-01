#pragma once
// synth/synth.h - umbrella include for the shared synth DSP library (namespace synth).
// Header-only; include what you need or just this file. See each header for details.
#include "synth/util.h"         // math, midi->Hz, smoothing, mapping, Rng, ScopedFtz
#include "synth/envelope.h"     // Adsr, Declick
#include "synth/oscillators.h"  // BlepOsc, Supersaw, PdOsc, FmOp, Fm4, WavetableBank/Osc, Noise, AnalogDrift
#include "synth/filters_va.h"   // LadderFilter, Svf, OnePole, DcBlocker, CombFilter
#include "synth/saturation.h"   // shapers, Oversampler<2|4>, BitCrusher, CabinetEq
#include "synth/effects.h"      // DelayLine, Chorus, Ensemble, StereoDelay, Reverb, Widener
#include "synth/lfo.h"          // Lfo, syncDivision()
#include "synth/voice_alloc.h"  // VoiceAllocator<N>, VoiceEvent
