#pragma once
#include <cstddef>
#include "gui/pixel_gui.h"

namespace octo { class Octopussy; }

gui::Editor* createOctopussyEditor(PluginCore* core, const octo::Octopussy* dsp);
void octopussyEditorSize(int& w, int& h);

// implemented in octopussy.cpp
void octopussyGuiFrame(PluginCore* core);   // editor frame: sync while audio is idle, host display refresh
void octopussySyncViews(PluginCore* core);                              // keep panel views and raw params in step
int octopussyHiddenCustom(const PluginCore* core, char* buf, size_t n); // hidden settings the panel can't show
const char* octopussyPresetInfo(int program);                             // one line for the preset browser
