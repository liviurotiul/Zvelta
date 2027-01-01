// LBASS against the common checks (tools/testkit/checks.h)
#include "checks.h"

void tkConfigure(tk::CheckOpts& o) {
    // LBass can be set louder than +18 dBFS on purpose and with nothing moving: OUTPUT +12 dB, SUB LEVEL +6 dB, full TIGHT
    // makeup without LEVEL SAFE and PUNCH give up to +24 dBFS on the same guitar. 2 dB more for a knob that moves during a
    // note. Section "threads" of lbass_test.cpp does the same race against a measured maximum, and a tame one with a tight limit.
    o.lim.racePeakDbfs = 26.0;
}
