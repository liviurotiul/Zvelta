#pragma once
#include "gui/pixel_gui.h"

namespace pat { class Chain; }

gui::Editor* createPatinaEditor(PluginCore* core, pat::Chain* dsp);
void patinaEditorSize(int& w, int& h);
