#pragma once
// CRATER: sound material that two sections share. The impacts and the Reverse Crash are defined with these; the swells
// may reverse the same rings and halls. Implemented in crater_impacts.cpp and crater_risers.cpp.
#include "crater_chains.h"

namespace crater {
// Trailer Hit's hall alone, without random motion (reversed, that would be a jagged rise)
St trailerHall(const RenderCtx& c);
// Metal Hit's ring from 30 ms on, without sub, plus a long bright shimmer (2-8 kHz)
St metalRing(const RenderCtx& c);
// Deep Boom's dark hall alone
St boomHall(const RenderCtx& c);
// The Ash Gong, dry ring and hall
void gongParts(const RenderCtx& c, St& ring, St& hall);
// A crash cymbal, forward: dense plate modes whose highs bloom and die first, plus wash. Peak 1.
St synthCrash(uint64_t seed, double len);
} // namespace crater
