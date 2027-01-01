#pragma once
#include "gui/pixel_gui.h"

namespace kal { class Kaleido; }

gui::Editor* createKaleidoEditor(PluginCore* core, kal::Kaleido* dsp);
void kaleidoEditorSize(int& w, int& h);
