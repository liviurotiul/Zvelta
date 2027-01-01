#pragma once
#include "gui/pixel_gui.h"

namespace bigfoot { class Engine; }

gui::Editor* createBigfootEditor(PluginCore* core, bigfoot::Engine* eng);
void bigfootEditorSize(int& w, int& h);
