// Plastikeys against the common checks (tools/testkit/checks.h)
#include "checks.h"

void tkConfigure(tk::CheckOpts& o) {
    // a held chord leans up to 5.1 dB to one side: the first repeat of the ping-pong echo decides it. Over a phrase it evens out
    o.lim.chordBalanceDb = 6;
}
