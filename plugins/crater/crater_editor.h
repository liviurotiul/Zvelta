#pragma once
// CRATER's window: the key map (5 octaves x 12 keys), a small moon that every hit lands on, and the knobs.
#include <array>

#include "crater_engine.h"
#include "gui/pixel_gui.h"

namespace crater {

class CraterCore;

// Everything the editor shows of the engine, read once per frame from lock-free atomics.
struct GuiState {
    struct Sound {
        uint32_t hits = 0;                       // (count << 8) | velocity
        SoundStatus status = SoundStatus::Ready;
        float landing = -1.f;                    // 0..1 = how far a swell or riser has come, < 0 = none on its way
        int bar = 0;                             // the bar it lands on, 0 = unknown (the transport stands still)
    };
    std::array<Sound, kMaxSounds> s{};
    int last = -1;                               // the last sound played
    int pending = 0;                             // renders still missing
    SnareStatus snare = SnareStatus::Synth;
    float peak = 0.f;                            // output peak since the last frame
};
GuiState readGuiState(Engine& e);

class CraterEditorBase : public gui::Editor {
public:
    using gui::Editor::Editor;
    // ---- tests and screenshots
    virtual void setView(const GuiState* s) = 0; // show this state instead of the engine's; nullptr = the engine again
    virtual void step(int frames) = 0;           // lets the animation run (30 frames = 1 second)
    virtual bool click(int x, int y) = 0;        // a click beside the knobs
    virtual bool drop(const char* utf8Path) = 0; // a file dropped on the window
    virtual int visitor() const = 0;             // 0 = nobody there, 1 = somebody walks, 2 = and left a flag
};
CraterEditorBase* createCraterEditor(CraterCore* core);
void craterEditorSize(int& w, int& h);
gui::Rect mapCell(int note);                     // where a key is drawn (36 .. 95)

} // namespace crater
