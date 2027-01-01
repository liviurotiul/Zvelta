// Patina - lo-fi device transformer: the whole sound plays "from" a cassette, record, radio, phone...
// Two controls: Mix (an amount morph, 0 = bit-exact clean) and Device (stepped, = the program list). The third
// parameter, Voicing, is not a control: it lets sessions saved with v1.0 keep the v1.0 devices.
#include <atomic>
#include <cmath>
#include <cstdio>
#include "core/plugin_core.h"
#include "patina_dsp.h"
#include "patina_editor.h"

namespace {

enum { pMix, pDevice, pVoicing, kNumParams };

// Order = persistent IDs. Append only.
const ParamInfo kParams[kNumParams] = {
    {"Mix", "%", 1.0f, 0,
     "0 = exactly clean, 100 = fully through the device. Morphs every stage instead of blending, so it never "
     "flanges. Slam it to 0 on a downbeat for full fidelity."},
    {"Device", "", 0.0f, pat::kDeviceSteps,
     "What the sound plays through: tape, disc, radio, room, phone or sampler (18 devices). Automatable: a "
     "switch crossfades device to device in 25-50 ms, so you can change device in time with the song."},
    {"Voicing", "", 1.0f, 1,
     "V1.1: the devices with their boxes, horns and drifting mechanics. V1.0: as in the first version. Projects saved "
     "with the first version open as V1.0."},
};

const char* const kProgramNames[pat::kNumDevices] = {
    "Cassette", "Pocket Player", "Car Cassette", "Stretched Tape", "Video Tape", "Memo Recorder", "Vinyl",
    "Shellac 78", "AM Radio", "FM Radio", "Next Room", "Phone Call", "Phone Speaker", "Twelve Bit", "Dusty Loop",
    "Disco Pump", "Handheld Game", "Empty Arena"};

// row p = {Mix 1, Device p, Voicing 1.1}: a host program change gives the device at full amount
struct ProgramTable {
    float v[pat::kNumDevices * kNumParams];
    ProgramTable() {
        for (int p = 0; p < pat::kNumDevices; ++p) {
            v[p * kNumParams + pMix] = 1.0f;
            v[p * kNumParams + pDevice] = pat::deviceValue(p);
            v[p * kNumParams + pVoicing] = 1.0f;
        }
    }
};
const ProgramTable kPrograms;

class PatinaCore : public PluginCore {
public:
    PatinaCore() : PluginCore(kNumParams, kParams, pat::kNumDevices, kProgramNames, kPrograms.v) {
        setPresetParam(pDevice);
    }

    const char* programCategory(int p) const override { return pat::catName(pat::device(p).cat); }

    // the Device grid is finer than the device list (patina_dsp.h), so the step is not the program number
    int currentProgram() const override { return pat::deviceIndex(param(pDevice)); }
    // a state without the parameter was written by v1.0
    float legacyValue(int i) const override { return i == pVoicing ? 0.0f : PluginCore::legacyValue(i); }
    // a program is a device: picked by the host in an old session it keeps the session's voicing, like the window does
    bool presetKeeps(int i) const override { return i == pVoicing; }

    void formatParam(int i, float v, char* buf, size_t n) const override {
        if (i == pDevice) std::snprintf(buf, n, "%s", pat::device(pat::deviceIndex(v)).shortName);
        else if (i == pVoicing) std::snprintf(buf, n, "%s", v >= 0.5f ? "V1.1" : "V1.0");
        else std::snprintf(buf, n, "%.0f", v * 100.0);
    }

    void prepare(double sampleRate, int maxBlock) override {
        fs_.store(sampleRate, std::memory_order_relaxed);
        dsp_.prepare(sampleRate, maxBlock);
    }
    void reset() override { dsp_.reset(); }
    int latencySamples() const override { return 0; }
    // rooms ring on, tape devices hold a few ms of sound
    int tailSamples() const override {
        const pat::Device& d = pat::device(pat::deviceIndex(param(pDevice)));
        const double sec = d.hallSec > 0 ? 1.3 * d.hallSec : d.roomDb != 0 ? 0.6 : 0.08;
        return (int)(sec * fs_.load(std::memory_order_relaxed));
    }

    void process(const float* const* in, float* const* out, int n) override {
        ScopedFlushDenormals ftz;
        dsp_.process(in[0], in[1], out[0], out[1], n, param(pMix), pat::deviceIndex(param(pDevice)),
                     param(pVoicing) >= 0.5f ? 1 : 0, transport());
    }

    gui::Editor* createEditor() override { return createPatinaEditor(this, &dsp_); }
    void editorSize(int& w, int& h) const override { patinaEditorSize(w, h); }

    pat::Chain& dsp() { return dsp_; }

private:
    pat::Chain dsp_;
    std::atomic<double> fs_{48000.0};
};

} // namespace

const PluginDescriptor& pluginDescriptor() {
    static const PluginDescriptor d = {
        "Patina", PLUGIN_VENDOR, PLUGIN_URL, "1.1.0", 1100,
        ('L' << 24) | ('v' << 16) | ('P' << 8) | 't',
        {0x7414AFF0, 0xB95B4A64, 0x843815D3, 0xBCEC48EC},
        "Fx|Distortion",
    };
    return d;
}

PluginCore* createPluginCore() { return new PatinaCore(); }

// test access to the engine
pat::Chain* patinaEngine(PluginCore* c) { return &static_cast<PatinaCore*>(c)->dsp(); }
