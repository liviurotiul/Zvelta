#pragma once
#include <atomic>
#include <cstdint>
#include "gui/pixel_gui.h"

namespace pk { class Engine; struct PatchDef; }

// What the editor needs from the core about the patch the knobs belong to (GUI thread).
struct PatchLink {
    virtual ~PatchLink() {}
    virtual float meaning(int param) const = 0;   // the value a knob stands for: the host may have moved Patch alone
    virtual void settle() = 0;                    // writes those values into the parameters
    virtual void chosenFromList() = 0;            // a patch is about to be loaded from the list
    virtual void switchResponse() = 0;            // FULL <-> CLASSIC, the knobs move so that they mean the same
};

// click: a key clicked on the screen keyboard (key | velocity << 8), taken by process()
gui::Editor* createPlastikeysEditor(PluginCore* core, PatchLink* link, const pk::Engine* engine, std::atomic<uint32_t>* click);
const char* plastikeysWheelText(const pk::PatchDef& p);   // what the mod wheel does, for the LCD
void plastikeysEditorSize(int& w, int& h);
