// Bigfoot against the common checks (tools/testkit/checks.h)
#include "checks.h"

void tkConfigure(tk::CheckOpts& o) {
    // PATCH (10) is the preset selector, not a knob: a jump is a program change, a new sound that starts after a
    // 6 ms fade through silence. common.presets measures exactly that for every pair of neighbours. (The zipper
    // check leaves selectors out by itself only when they have one step per program; this one has finer steps so
    // that the patches of version 1.0 keep their stored values.)
    // WALK (13): a jump starts or stops a riff on the held key, so notes begin there; Bigfoot_test:walk checks it.
    o.skipParams = {10, 13};
}
