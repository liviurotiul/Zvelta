#pragma once
// Prism wavetables: 7 banks x 8 frames, built once (static, shared by all instances) with the
// FFT through synth::WavetableBank (band-limited mip levels). Frames are RMS-matched (peak
// limited), so morphing through a table keeps the loudness steady.
#include "synth/oscillators.h"
#include "prism_patches.h"

namespace prism {

constexpr int kTableFrames = 8;

// first call builds every table (thread-safe static init, ~tens of ms); later calls are free
const synth::WavetableBank& wavetable(int id);
double wavetableBuildMs();

} // namespace prism
