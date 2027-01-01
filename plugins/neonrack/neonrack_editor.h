#pragma once
#include "gui/pixel_gui.h"

namespace neon { class Rack; }

gui::Editor* createNeonRackEditor(PluginCore* core, neon::Rack* rack);
void neonRackEditorSize(int& w, int& h);
