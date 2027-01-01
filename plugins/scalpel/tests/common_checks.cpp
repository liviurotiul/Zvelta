// SCALPEL against the common checks (tools/testkit/checks.h)
#include "checks.h"

void tkConfigure(tk::CheckOpts& o) {
    // A boost in front of the amp: pushing the amp harder is the job, and a driven amp turns the extra level into tone
    // (behind the reference amp all styles are within 3 LU, Scalpel_test:presets). Bare pedal: -2 .. +5.5 dB.
    o.lim.loudnessDb = 6.0;
}
