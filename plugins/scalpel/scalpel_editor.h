#pragma once
#include "gui/pixel_gui.h"

namespace scl { class Engine; struct Settings; }

gui::Editor* createScalpelEditor(PluginCore* core, scl::Engine* dsp);
void scalpelEditorSize(int& w, int& h);
int scalpelBeats(const gui::Editor* e);        // test access: beats the heart monitor has drawn

// implemented in scalpel.cpp
scl::Engine* scalpelEngine(PluginCore* c);
scl::Settings scalpelSettings(const PluginCore* c);
