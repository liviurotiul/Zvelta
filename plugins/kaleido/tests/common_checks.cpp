// KALEIDO against the common checks (tools/testkit/checks.h)
#include "checks.h"

void tkConfigure(tk::CheckOpts& o) {
    // The alias check takes everything at the fold-back frequencies of a sine for aliasing. LO-FI aliases on purpose, and
    // the loose splices and MAGIC trails fill those places with a comb of wobbling pitches at any sample rate.
    // Kaleido_test:lofirates measures the dirt of LO-FI.
    o.skip = "alias";
    // The grains and the chorus run freely, so the same bars come out up to +-0.6 dB (wet only: +-1 dB) louder or softer
    // after a different pause, with any version and without any bad input. The limit of 1 dB is inside that.
    o.lim.recoverDb = 1.5;
    // The presets keep the levels they have always had (Endless Jet +6.0, Ascension +4.3 dB).
    o.lim.loudnessDb = 6.3;
}
