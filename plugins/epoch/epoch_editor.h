#pragma once
#include "gui/pixel_gui.h"

namespace epoch { class Engine; }

gui::Editor* createEpochEditor(PluginCore* core, epoch::Engine* engine);
void epochEditorSize(int& w, int& h);
// test hook: the next editor opens with knob k's readout shown (-1 = patch page)
void epochEditorTestShowKnob(int k);
