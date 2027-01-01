// <Name>_check: the checks every plugin has to pass (checks.h).
#include "checks.h"

#ifndef TK_HAS_CONFIG
void tkConfigure(tk::CheckOpts&) {}
#endif

int main(int argc, char** argv) {
    tk::init(argc, argv);
    tk::CheckOpts o;
    tkConfigure(o);
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--report") o.report = true;
        if (std::string(argv[i]) == "--full") o.full = true;
    }
    tk::commonChecks(o);
    return tk::finish((std::string(pluginDescriptor().name) + " (common checks)").c_str());
}
