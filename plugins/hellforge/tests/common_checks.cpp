// HELLFORGE against the common checks (tools/testkit/checks.h)
#include "checks.h"

void tkConfigure(tk::CheckOpts& o) {
    // PATCH (10) is the preset selector, not a knob: a jump is a program change, a new sound that starts after an
    // 8 ms fade through silence. common.presets measures exactly that for every pair of neighbours. (The zipper
    // check leaves selectors out by itself only when they have one step per program; this one has finer steps so
    // that the patches of version 2.0 keep their stored values.)
    o.skipParams = {10};
}
