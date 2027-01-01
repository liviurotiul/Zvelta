#pragma once
#include "gui/pixel_gui.h"
#include <atomic>

// Read-only view of the core for the editor (lock-free: relaxed atomics written by the audio thread) and the
// ADV "fold in" plan.
class LBassScopeSource {
public:
    virtual ~LBassScopeSource() {}
    // output waveform, (L+R)/2, about 6 kHz: ring of 1024. Newest sample = scopeSample(scopeWrite() - 1)
    virtual int scopeWrite() const = 0;
    virtual float scopeSample(int i) const = 0;
    // input and output for a spectrum, mono, specRate() Hz (22-24 kHz): rings of 4096 with a common write index
    virtual int specWrite() const = 0;
    virtual float specIn(int i) const = 0;
    virtual float specOut(int i) const = 0;
    virtual float specRate() const = 0;
    // Peaks (linear, fall 35 dB/s). kOut = max(|L|, |R|) at full rate, so it is a true clip hint at >= 1; kLow = low
    // band before TIGHT; kHarm / kGrowl / kClank = what each layer adds. kTightDb = gain TIGHT applies now, in dB.
    enum Meter { kOut, kLow, kHarm, kGrowl, kClank, kTightDb, kNumMeters };
    virtual float meter(Meter m) const = 0;
    // Params and values that move an active v1.2 Tighten / Harm Trim value into TIGHT / HARMONICS with the
    // same sound (Mud Cut is re-trimmed so the 300 Hz cut stays). Returns the count (0 = nothing to fold).
    virtual int foldPlan(int* params, float* values) const = 0;
    // which picture the display shows (sonar, spectrum, scope). Kept here so that it survives closing the window;
    // GUI thread only, not saved with the project.
    virtual std::atomic<int>& displayView() const = 0;
};

gui::Editor* createLBassEditor(PluginCore* core, const LBassScopeSource* scope);
void lbassEditorSize(int& w, int& h);
