// Patina breaks two common rules on purpose.
#include "checks.h"

void tkConfigure(tk::CheckOpts& o) {
    // A tape, a record or a radio hisses as long as it runs (-40 .. -70 dBFS): the hiss is part of the effect and stops
    // with the transport, not with the input. Patina_test:noise checks its level and that it stops.
    o.lim.tailDbfs = -40.0;
    // Twelve Bit, Dusty Loop and Handheld Game are sample converters without filters: folding is their sound (Twelve Bit:
    // -41 dBc here; the devices without a converter that this check plays stay below -55).
    o.lim.aliasDbc = -38.0;
}
