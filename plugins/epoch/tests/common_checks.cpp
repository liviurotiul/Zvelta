// Epoch against the common checks (tools/testkit/checks.h)
#include <cstring>
#include "checks.h"

void tkConfigure(tk::CheckOpts& o) {
    // PATCH (10) is the preset selector and ERA (11) chooses between two versions of every patch: a jump is a program
    // change, a new sound that starts after an 8 ms fade through silence (a struck patch strikes again). common.presets
    // measures that for every pair of neighbours, Epoch_test:era for ERA. (The zipper check leaves selectors out by
    // itself only when they have one step per program; PATCH has finer steps so that the patches of version 1.0 keep
    // their stored values.)
    o.skipParams = {10, 11};
    // The oscillators and the ladder run at the host rate, as in version 1.0: at 48 kHz they roll off a little towards
    // the top, so 4-8 kHz (22 dB under the body of Braam Stab, the worst case) comes up by 3.5 dB at 176.4 kHz. Evening
    // that out would change the sound of old sessions at 44.1 / 48 kHz.
    o.lim.rateBandDb = 4.0;
    // The common chord lasts two seconds; a noise riser that needs four bars is still at its quiet start there (White
    // Riser -32 LUFS). It takes part with ATTACK at one bar, so that its peak falls into the chord.
    // Epoch_test:level.play matches the patches on what their play hints ask for (within 5 dB).
    o.setup = [](PluginCore* c) {
        if (!std::strcmp(c->programName(c->currentProgram()), "White Riser")) c->setParam(2, 0.1f);
    };
}
