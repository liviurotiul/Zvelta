#pragma once
// The CRATER plugin class, for the editor and the tests.
#include "crater_engine.h"

namespace crater {

constexpr int kNumPresets = 10;
extern const float kPresetTable[kNumPresets][kNumParams];

class CraterCore : public PluginCore {
public:
    CraterCore();
    bool presetKeeps(int i) const override { return i == P_KEY || i == P_LENGTH || i == P_SNARE; }     // they belong to the song
    void formatParam(int i, float v, char* buf, size_t n) const override;
    void prepare(double sampleRate, int maxBlock) override;
    void reset() override { engine_.reset(); }
    int tailSamples() const override { return (int)(12.0 * fs_); }
    void process(const float* const* in, float* const* out, int n) override;
    gui::Editor* createEditor() override;
    void editorSize(int& w, int& h) const override;
    std::vector<uint8_t> extraState() const override { return engine_.extraState(); }
    void setExtraState(const void* data, size_t size) override { engine_.setExtraState(data, size); }

    Engine& engine() { return engine_; }
    // A snare dropped on the window: loads it and switches SNARE to YOURS. false: it can't be read, and nothing has changed.
    // "" removes the snare. Not for the audio thread
    bool dropSnare(const char* utf8Path);
private:
    double fs_ = 48000;
    Engine engine_;
};

} // namespace crater
