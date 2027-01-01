#pragma once
#include "gui/pixel_gui.h"

namespace hf { class Engine; }

gui::Editor* createHellforgeEditor(PluginCore* core, const hf::Engine* engine);
void hellforgeEditorSize(int& w, int& h);
