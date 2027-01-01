// What the checks every plugin has to pass (tools/testkit/checks.h) need to know about CRATER.
#include "checks.h"
#include "crater_core.h"

void tkConfigure(tk::CheckOpts& o) {
    using namespace crater;
    o.notes = {38, 48, 84};                         // Classic Bomb, Deep Boom, Rumble Kick (57 is an empty key)
    // The checks play faster than real time from the first block on. A sound that isn't rendered yet is skipped live and
    // rendered inside process() once the host is a second ahead, so wait for the renders
    o.setup = [](PluginCore* c) { static_cast<CraterCore*>(c)->engine().waitReady(60); };
    o.settled = o.setup;
    o.turnNotes = o.notes;                          // (the turn checks play other keys in between: here every key is another sound)
    o.skipTurn = {P_SNARE, P_LENGTH};               // needs a WAV; moves the end of a riser by bars (Crater_test:land-risers)
    // One-shots ring for up to 12 s whatever comes next, so 6 s after a storm of notes there is more to hear than without
    // it. Section "voices" of Crater_test waits longer and compares then
    o.lim.recoverDb = 1000;
    // alloc: the check turns every knob and switches to offline while it plays; an export renders inside process() on
    //        purpose. Sections "export" and "realtime" of Crater_test count the allocations in realtime
    // alias: reports a synthesizer's held high note, which CRATER doesn't have
    o.skip = "alloc,alias";
}
