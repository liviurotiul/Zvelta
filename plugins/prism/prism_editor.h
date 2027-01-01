#pragma once
#include "gui/pixel_gui.h"

namespace prism { class Engine; }

gui::Editor* createPrismEditor(PluginCore* core, const prism::Engine* eng);
void prismEditorSize(int& w, int& h);
