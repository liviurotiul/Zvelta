// Generic VST3 wrapper around PluginCore (Windows and Linux).
// Single-component design (processor + controller in one object), written directly against
// Steinberg's MIT-licensed pluginterfaces headers; no other SDK code is needed.
// The audio path (buffers, sub-blocks, bypass, MIDI queue) lives in common/core/host_engine.h.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/vstspeaker.h"

#include "../core/host_engine.h"
#include "../core/plugin_core.h"
#include "../gui/pixel_gui.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

// Byte order of a class ID: the COM layout on Windows, plain big-endian words elsewhere (exactly what
// Steinberg's INLINE_UID does). The four words are the identity, so hosts match projects across systems.
void makeTUID(TUID out, const uint32_t l[4]) {
#if COM_COMPATIBLE
    static const uint8_t order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
#else
    static const uint8_t order[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
#endif
    for (int i = 0; i < 16; ++i) out[i] = (char)(uint8_t)(l[order[i] >> 2] >> (24 - 8 * (order[i] & 3)));
}

bool sameIID(const void* a, const TUID b) { return FUnknownPrivate::iidEqual(a, b); }

void toStr16(TChar* dst, const char* src, int max) {
    int i = 0;
    for (; i < max - 1 && src[i]; ++i) dst[i] = (TChar)(unsigned char)src[i];
    dst[i] = 0;
}

void copyAscii(char* dst, const char* src, size_t max) {
    size_t i = 0;
    for (; i + 1 < max && src[i]; ++i) dst[i] = src[i];
    dst[i] = 0;
}

uint32_t nowMs() {
    return (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

#define REFCOUNT_IMPL                                                         \
    std::atomic<int32> refs_{1};                                              \
    uint32 PLUGIN_API addRef() override { return (uint32)++refs_; }           \
    uint32 PLUGIN_API release() override {                                    \
        const int32 r = --refs_;                                              \
        if (r == 0) delete this;                                              \
        return (uint32)r;                                                     \
    }

class Vst3Plugin;

// ---------------------------------------------------------------- wrapper-owned parameters
// Their IDs live far outside the core's index range (core parameter i has ID i) and are listed after the
// core's parameters, so existing IDs and list positions never move.
//
// Instruments: hidden parameters the host maps MIDI controllers onto (IMidiMapping); changes arrive as
// parameter changes and are converted back into MidiEvents. Append only. The default is the value at which the
// controller does nothing (a host may send it): CC74 (brightness) is neutral in the middle.
const ParamID kMidiParamBase = 100000;
// Hosts show a list parameter as a menu with one entry per step. Patch selectors on a finer grid (see currentProgram() in
// plugin_core.h) have hundreds of steps for a few dozen patches: those stay stepped, but are no menu.
const int kMaxListSteps = 64;
struct MidiCtrl { int16 cc; const char* name; float def; };
const MidiCtrl kMidiCtrl[] = {
    {1, "MIDI Mod Wheel", 0.f},   {2, "MIDI Breath", 0.f},
    {11, "MIDI Expression", 1.f}, {64, "MIDI Sustain", 0.f},
    {74, "MIDI CC74", 64.f / 127.f}, {kAfterTouch, "MIDI Aftertouch", 0.f},
    {kPitchBend, "MIDI Pitch Bend", 0.5f},
    {120, "MIDI All Sound Off", 0.f}, {121, "MIDI Reset Controllers", 0.f}, {123, "MIDI All Notes Off", 0.f},
};
const int kNumMidiParams = (int)(sizeof kMidiCtrl / sizeof kMidiCtrl[0]);

// Effects: the host's bypass button (kIsBypass). Not a panel control.
const ParamID kBypassParam = 110000;
const int kBypassLane = -2;

// Optional block behind the core's state: magic, payload bytes, flags (bit 0 = bypassed). Written only when
// it says something, so states stay byte-identical to older versions otherwise; older versions ignore it.
const uint32_t kExtraMagic = 0x4C54565A; // 'ZVTL'

// ---------------------------------------------------------------- view
class Vst3View : public IPlugView, public IPlugViewContentScaleSupport,
#if SMTG_OS_LINUX
                 public Linux::IEventHandler, public Linux::ITimerHandler,
#endif
                 public gui::EditorHost {
public:
    explicit Vst3View(Vst3Plugin* owner);
    virtual ~Vst3View();
    REFCOUNT_IMPL
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (sameIID(iid, FUnknown_iid) || sameIID(iid, IPlugView_iid)) *obj = static_cast<IPlugView*>(this);
        else if (sameIID(iid, IPlugViewContentScaleSupport_iid)) *obj = static_cast<IPlugViewContentScaleSupport*>(this);
#if SMTG_OS_LINUX
        else if (sameIID(iid, Linux::IEventHandler_iid)) *obj = static_cast<Linux::IEventHandler*>(this);
        else if (sameIID(iid, Linux::ITimerHandler_iid)) *obj = static_cast<Linux::ITimerHandler*>(this);
#endif
        else { *obj = nullptr; return kNoInterface; }
        addRef();
        return kResultOk;
    }
    tresult PLUGIN_API isPlatformTypeSupported(FIDString type) override {
#if SMTG_OS_WINDOWS
        const FIDString mine = kPlatformTypeHWND;
#else
        const FIDString mine = kPlatformTypeX11EmbedWindowID;
#endif
        return (type && std::strcmp(type, mine) == 0) ? kResultTrue : kResultFalse;
    }
    tresult PLUGIN_API attached(void* parent, FIDString type) override;
    tresult PLUGIN_API removed() override;
    tresult PLUGIN_API onWheel(float) override { return kResultFalse; }
    tresult PLUGIN_API onKeyDown(char16, int16, int16) override { return kResultFalse; }
    tresult PLUGIN_API onKeyUp(char16, int16, int16) override { return kResultFalse; }
    tresult PLUGIN_API getSize(ViewRect* size) override;
    tresult PLUGIN_API onSize(ViewRect* size) override;
    tresult PLUGIN_API onFocus(TBool) override { return kResultOk; }
    tresult PLUGIN_API setFrame(IPlugFrame* frame) override;
    tresult PLUGIN_API canResize() override { return kResultTrue; }
    tresult PLUGIN_API checkSizeConstraint(ViewRect* rect) override;

    // IPlugViewContentScaleSupport
    tresult PLUGIN_API setContentScaleFactor(ScaleFactor factor) override;

#if SMTG_OS_LINUX
    void PLUGIN_API onFDIsSet(Linux::FileDescriptor) override {
        addRef(); // the host may drop the view from inside a callback
        if (editor_) editor_->onFdReadable();
        release();
    }
    void PLUGIN_API onTimer() override {
        addRef();
        if (editor_) editor_->onTick();
        release();
    }
#endif

    // gui::EditorHost: the user picked another size inside the plugin
    bool requestResize(int w, int h) override;

private:
    float startScale() const;
    void sizeAt(float scale, int& w, int& h) const;
    void closeEditor();
    void attachLoop();
    void detachLoop();

    Vst3Plugin* owner_;
    gui::Editor* editor_ = nullptr;
    IPlugFrame* frame_ = nullptr;
    float contentScale_ = 1.f;
#if SMTG_OS_LINUX
    Linux::IRunLoop* loop_ = nullptr;
    bool fdOn_ = false, timerOn_ = false;
#endif
};

// ---------------------------------------------------------------- plugin
class Vst3Plugin : public IComponent, public IAudioProcessor, public IEditController,
                   public IProcessContextRequirements, public IMidiMapping, public HostLink,
                   private hosting::ParamSink {
public:
    PluginCore* core;
    const bool instrument;
    std::shared_ptr<gui::EditorSession> guiSession; // undo and A/B survive closing the window
    float viewScale = 0.f;                          // window size set by dragging the host window (0 = user's default)
    FUnknown* hostContext = nullptr;

    Vst3Plugin() : core(createPluginCore()), instrument(pluginDescriptor().isInstrument) {
        core->host = this;
        render_.init(core, instrument);
        lanes_.prepare(core->numParams() + 8);
        autoMs_.reset(new std::atomic<uint32_t>[(size_t)core->numParams()]);
        for (int i = 0; i < core->numParams(); ++i) autoMs_[(size_t)i].store(0);
        for (int i = 0; i < kNumMidiParams; ++i) midiVals_[i].store(kMidiCtrl[i].def);
        std::memset(idPitch_, 0xFF, sizeof idPitch_);
    }
    virtual ~Vst3Plugin() {
        terminate();
        delete core;
    }

    REFCOUNT_IMPL

    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (sameIID(iid, FUnknown_iid) || sameIID(iid, IPluginBase_iid) || sameIID(iid, IComponent_iid))
            *obj = static_cast<IComponent*>(this);
        else if (sameIID(iid, IAudioProcessor_iid)) *obj = static_cast<IAudioProcessor*>(this);
        else if (sameIID(iid, IEditController_iid)) *obj = static_cast<IEditController*>(this);
        else if (sameIID(iid, IProcessContextRequirements_iid)) *obj = static_cast<IProcessContextRequirements*>(this);
        else if (instrument && sameIID(iid, IMidiMapping_iid)) *obj = static_cast<IMidiMapping*>(this);
        else { *obj = nullptr; return kNoInterface; }
        addRef();
        return kResultOk;
    }

    // ---- HostLink (GUI -> host, UI thread)
    void beginEdit(int i) override { if (handler_) handler_->beginEdit((ParamID)i); }
    void performEdit(int i, float v) override { if (handler_) handler_->performEdit((ParamID)i, v); }
    void endEdit(int i) override { if (handler_) handler_->endEdit((ParamID)i); }
    void updateDisplay() override { if (handler_) handler_->restartComponent(kParamValuesChanged); }
    // restartComponent() belongs to the UI thread and lets the host re-enter setActive()/setupProcessing(),
    // so it must not be called from process() or from inside those functions. After setupProcessing() the
    // host asks for the latency anyway; otherwise the notice goes out with the next UI-thread call.
    void latencyChanged() override {
        if (inSetup_ || audioThread_.load(std::memory_order_relaxed) == std::this_thread::get_id()) {
            latencyPending_.store(true, std::memory_order_relaxed);
            return;
        }
        latencyPending_.store(false, std::memory_order_relaxed);
        if (handler_) handler_->restartComponent(kLatencyChanged);
    }

    // ---- IPluginBase
    tresult PLUGIN_API initialize(FUnknown* context) override {
        if (context) context->addRef();
        if (hostContext) hostContext->release();
        hostContext = context;
        return kResultOk;
    }
    tresult PLUGIN_API terminate() override {
        if (handler_) { handler_->release(); handler_ = nullptr; }
        if (hostContext) { hostContext->release(); hostContext = nullptr; }
        return kResultOk;
    }

    // ---- IComponent
    tresult PLUGIN_API getControllerClassId(TUID) override { return kNotImplemented; } // single component
    tresult PLUGIN_API setIoMode(IoMode) override { return kResultOk; }
    int32 PLUGIN_API getBusCount(MediaType type, BusDirection dir) override {
        if (instrument) {
            if (type == kEvent) return dir == kInput ? 1 : 0;
            return (type == kAudio && dir == kOutput) ? 1 : 0;
        }
        return type == kAudio ? 1 : 0;
    }
    tresult PLUGIN_API getBusInfo(MediaType type, BusDirection dir, int32 index, BusInfo& bus) override {
        if (index != 0 || getBusCount(type, dir) < 1) return kInvalidArgument;
        bus.mediaType = type;
        bus.direction = dir;
        bus.busType = kMain;
        bus.flags = BusInfo::kDefaultActive;
        if (type == kEvent) {
            bus.channelCount = 16;
            toStr16(bus.name, "MIDI In", 128);
        } else {
            bus.channelCount = (dir == kInput ? monoIn_ : monoOut_) ? 1 : 2;
            toStr16(bus.name, dir == kInput ? "Input" : "Output", 128);
        }
        return kResultOk;
    }
    tresult PLUGIN_API getRoutingInfo(RoutingInfo&, RoutingInfo&) override { return kNotImplemented; }
    tresult PLUGIN_API activateBus(MediaType type, BusDirection dir, int32 index, TBool) override {
        return (index == 0 && getBusCount(type, dir) > 0) ? kResultOk : kInvalidArgument;
    }
    tresult PLUGIN_API setActive(TBool state) override {
        if (state) {
            if (!render_.prepared() && !prepare(render_.sampleRate(), render_.maxBlock())) return kResultFalse; // no setupProcessing() yet
            inSetup_ = true;
            const bool ok = render_.reset(&midi_);
            inSetup_ = false;
            if (!ok) return kResultFalse; // called from inside process()
        }
        active_.store(state != 0, std::memory_order_relaxed);
        return kResultOk;
    }
    tresult PLUGIN_API setState(IBStream* state) override {
        if (!state) return kInvalidArgument;
        std::vector<uint8_t> buf;
        char tmp[1024];
        while (buf.size() <= PluginCore::kMaxStateBytes) {
            int32 got = 0;
            const tresult r = state->read(tmp, sizeof tmp, &got);
            if (got > 0) buf.insert(buf.end(), tmp, tmp + std::min<int32>(got, (int32)sizeof tmp)); // some hosts report the last piece with an error
            if (r != kResultOk || got <= 0) break;
        }
        if (buf.size() > PluginCore::kMaxStateBytes || !core->loadState(buf.data(), buf.size())) return kResultFalse;
        bool bypass = false;
        uint32_t n = 0, x[3];
        std::memcpy(&n, buf.data() + 8, 4);
        for (size_t at = 16 + 4 * (size_t)n; at + sizeof x <= buf.size(); at += 8 + (size_t)x[1]) { // the core may have a chunk here too
            std::memcpy(x, buf.data() + at, sizeof x);
            if (x[0] == kExtraMagic && x[1] >= 4) bypass = (x[2] & 1u) != 0;
        }
        if (!instrument) render_.setBypass(bypass);
        return kResultOk;
    }
    tresult PLUGIN_API getState(IBStream* state) override {
        if (!state) return kInvalidArgument;
        std::vector<uint8_t> s = core->saveState();
        if (render_.bypass()) {
            const uint32_t x[3] = {kExtraMagic, 4, 1};
            const uint8_t* p = (const uint8_t*)x;
            s.insert(s.end(), p, p + sizeof x);
        }
        if (s.size() > PluginCore::kMaxStateBytes) return kResultFalse; // setState() would refuse it: tell the host now
        int32 written = -1; // stays -1 if the host does not report it
        const tresult r = state->write(s.data(), (int32)s.size(), &written);
        return r == kResultOk && (written == -1 || written == (int32)s.size()) ? kResultOk : kResultFalse;
    }

    // ---- IAudioProcessor
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement* ins, int32 nIn, SpeakerArrangement* outs, int32 nOut) override {
        if (instrument) return (nIn == 0 && nOut == 1 && outs && outs[0] == SpeakerArr::kStereo) ? kResultTrue : kResultFalse;
        if (nIn != 1 || nOut != 1 || !ins || !outs) return kResultFalse;
        const bool mi = ins[0] == SpeakerArr::kMono, mo = outs[0] == SpeakerArr::kMono;
        if ((!mi && ins[0] != SpeakerArr::kStereo) || (!mo && outs[0] != SpeakerArr::kStereo) || (mo && !mi)) return kResultFalse;
        monoIn_ = mi;   // mono in feeds both sides, mono out is the left side
        monoOut_ = mo;
        return kResultTrue;
    }
    tresult PLUGIN_API getBusArrangement(BusDirection dir, int32 index, SpeakerArrangement& arr) override {
        if (index != 0 || (instrument && dir == kInput)) return kInvalidArgument;
        arr = (dir == kInput ? monoIn_ : monoOut_) ? SpeakerArr::kMono : SpeakerArr::kStereo;
        return kResultOk;
    }
    tresult PLUGIN_API canProcessSampleSize(int32 s) override { return s == kSample32 ? kResultTrue : kResultFalse; }
    uint32 PLUGIN_API getLatencySamples() override {
        latencyPending_.store(false, std::memory_order_relaxed);
        return (uint32)std::max(0, core->latencySamples());
    }
    tresult PLUGIN_API setupProcessing(ProcessSetup& setup) override {
        if (setup.symbolicSampleSize != kSample32) return kResultFalse;
        core->setOffline(setup.processMode == kOffline);
        return prepare(setup.sampleRate, setup.maxSamplesPerBlock) ? kResultOk : kResultFalse;
    }
    // may come from the audio thread: light work only
    tresult PLUGIN_API setProcessing(TBool) override { return kResultOk; }

    tresult PLUGIN_API process(ProcessData& data) override {
        const int32 n = data.numSamples;
        const bool sizeOk = data.symbolicSampleSize == kSample32;
        audioThread_.store(std::this_thread::get_id(), std::memory_order_relaxed);
        const bool entered = core->audioEnter(); // false: a setActive()/setupProcessing() is running right now
        core->setOffline(data.processMode == kOffline);
        collectParams(data.inputParameterChanges, sizeOk ? n : 0, entered);
        if (instrument && entered) collectEvents(data.inputEvents);
        if (n > 0 && sizeOk) renderBlock(data, entered);
        else if (entered) midi_.holdForNextBlock(); // parameter flush: events wait for the next audio
        if (entered) core->audioLeave();
        audioThread_.store(std::thread::id(), std::memory_order_relaxed);
        return n > 0 && !sizeOk ? kResultFalse : kResultOk;
    }
    uint32 PLUGIN_API getTailSamples() override { return (uint32)render_.tail(); }

    // ---- IProcessContextRequirements
    uint32 PLUGIN_API getProcessContextRequirements() override {
        return kNeedTempo | kNeedProjectTimeMusic | kNeedTransportState   // effects use tempo too (synced echoes)
             | kNeedTimeSignature | kNeedBarPositionMusic | kNeedCycleMusic; // bar lines and loop range
    }

    // ---- IMidiMapping (instruments only; the synths are omni, so every channel maps to the same parameters)
    tresult PLUGIN_API getMidiControllerAssignment(int32 busIndex, int16 channel, CtrlNumber ctrl, ParamID& id) override {
        if (!instrument || busIndex != 0 || channel < 0 || channel > 15) return kResultFalse;
        for (int i = 0; i < kNumMidiParams; ++i)
            if (kMidiCtrl[i].cc == ctrl) { id = kMidiParamBase + (ParamID)i; return kResultTrue; }
        return kResultFalse;
    }

    // ---- IEditController (getState/setState share their names with IComponent: a single component has one state)
    tresult PLUGIN_API setComponentState(IBStream* state) override { return state ? setState(state) : kInvalidArgument; }
    int32 PLUGIN_API getParameterCount() override { return core->numParams() + (instrument ? kNumMidiParams : 1); }
    bool isMidiParam(ParamID id) const { return instrument && id >= kMidiParamBase && id < kMidiParamBase + (ParamID)kNumMidiParams; }
    bool isBypassParam(ParamID id) const { return !instrument && id == kBypassParam; }
    bool isCoreParam(ParamID id) const { return id < (ParamID)core->numParams(); }

    tresult PLUGIN_API getParameterInfo(int32 index, ParameterInfo& info) override {
        if (index < 0 || index >= getParameterCount()) return kInvalidArgument;
        info = {};
        info.unitId = 0; // root unit
        const char* title;
        if (index < core->numParams()) {
            const ParamInfo& p = core->info(index);
            info.id = (ParamID)index;
            title = p.name;
            info.stepCount = p.stepCount; // the unit is part of the value text (hostText), so "Open" never reads "Open Hz"
            info.defaultNormalizedValue = p.defaultValue;
            info.flags = ParameterInfo::kCanAutomate | (p.stepCount > 0 && p.stepCount <= kMaxListSteps ? ParameterInfo::kIsList : 0);
        } else if (instrument) {
            const int slot = index - core->numParams();
            info.id = kMidiParamBase + (ParamID)slot;
            title = kMidiCtrl[slot].name;
            info.defaultNormalizedValue = kMidiCtrl[slot].def;
            info.flags = ParameterInfo::kIsHidden;
        } else {
            info.id = kBypassParam;
            title = "Bypass";
            info.stepCount = 1;
            info.flags = ParameterInfo::kCanAutomate | ParameterInfo::kIsBypass;
        }
        toStr16(info.title, title, 128);
        toStr16(info.shortTitle, title, 128);
        return kResultOk;
    }
    tresult PLUGIN_API getParamStringByValue(ParamID id, ParamValue v, String128 str) override {
        char b[64];
        if (isMidiParam(id)) std::snprintf(b, sizeof b, "%d", (int)std::lround(clamp01(v) * 127.0));
        else if (isBypassParam(id)) std::snprintf(b, sizeof b, "%s", v >= 0.5 ? "On" : "Off");
        else if (isCoreParam(id)) core->hostText((int)id, (float)v, b, sizeof b);
        else return kInvalidArgument;
        toStr16(str, b, 128);
        return kResultOk;
    }
    tresult PLUGIN_API getParamValueByString(ParamID id, TChar* str, ParamValue& v) override {
        if (!str) return kInvalidArgument;
        char b[64];
        int i = 0;
        for (; i < 63 && str[i]; ++i) b[i] = str[i] < 128 ? (char)str[i] : '?';
        b[i] = 0;
        double d = 0;
        if (isMidiParam(id)) {
            if (!hosting::parseNumber(b, d)) return kResultFalse;
            v = clamp01(d / 127.0);
            return kResultOk;
        }
        if (isBypassParam(id)) {
            const bool on = hosting::sameText(b, "on"), off = hosting::sameText(b, "off");
            if (!on && !off && !hosting::parseNumber(b, d)) return kResultFalse;
            v = on || (!off && d >= 0.5) ? 1.0 : 0.0;
            return kResultOk;
        }
        if (!isCoreParam(id)) return kInvalidArgument;
        if (!hosting::valueFromText(*core, (int)id, b, d)) return kResultFalse;
        v = d;
        return kResultOk;
    }
    ParamValue PLUGIN_API normalizedParamToPlain(ParamID, ParamValue v) override { return v; }
    ParamValue PLUGIN_API plainParamToNormalized(ParamID, ParamValue v) override { return v; }
    ParamValue PLUGIN_API getParamNormalized(ParamID id) override {
        if (isMidiParam(id)) return midiVals_[id - kMidiParamBase].load(std::memory_order_relaxed);
        if (isBypassParam(id)) return render_.bypass() ? 1.0 : 0.0;
        return isCoreParam(id) ? core->param((int)id) : 0.0;
    }
    tresult PLUGIN_API setParamNormalized(ParamID id, ParamValue v) override {
        if (isMidiParam(id)) { midiVals_[id - kMidiParamBase].store((float)clamp01(v), std::memory_order_relaxed); return kResultOk; }
        if (isBypassParam(id)) { render_.setBypass(v >= 0.5); return kResultOk; }
        if (!isCoreParam(id)) return kInvalidArgument;
        // Processor and controller are one object: while automation streams this parameter into process(),
        // the host also echoes (older) values here for display. The audio side is ahead; keep its value.
        const uint32_t a = autoMs_[id].load(std::memory_order_relaxed);
        if (a && active_.load(std::memory_order_relaxed) && (int32_t)(nowMs() - a) < 150) return kResultOk;
        core->setParam((int)id, (float)v);
        return kResultOk;
    }
    tresult PLUGIN_API setComponentHandler(IComponentHandler* h) override {
        if (h == handler_) return kResultOk;
        if (h) h->addRef();
        if (handler_) handler_->release();
        handler_ = h;
        return kResultOk;
    }
    IPlugView* PLUGIN_API createView(FIDString name) override {
        int w = 0, h = 0;
        core->editorSize(w, h);
        if (w <= 0 || !name || std::strcmp(name, ViewType::kEditor) != 0) return nullptr;
        if (latencyPending_.load(std::memory_order_relaxed)) latencyChanged();
        return new Vst3View(this);
    }

private:
    static double clamp01(double v) { return v >= 0.0 ? (v <= 1.0 ? v : 1.0) : 0.0; }

    bool prepare(double fs, int maxBlock) {
        inSetup_ = true;
        const bool ok = render_.prepare(fs, maxBlock);
        inSetup_ = false;
        return ok;
    }

    // hosting::ParamSink (audio thread)
    void setLaneValue(int id, float v) override {
        if (id == kBypassLane) render_.setBypass(v >= 0.5f);
        else core->setParam(id, v);
    }

    void collectParams(IParameterChanges* pc, int32 n, bool entered) {
        lanes_.clear();
        if (!pc) return;
        const int32 count = pc->getParameterCount();
        uint32_t ms = 0;
        for (int32 i = 0; i < count; ++i) {
            IParamValueQueue* q = pc->getParameterData(i);
            if (!q) continue;
            const int32 pts = q->getPointCount();
            if (pts <= 0) continue;
            const ParamID id = q->getParameterId();
            int32 offset = 0;
            ParamValue v = 0;
            if (isMidiParam(id)) {
                const int slot = (int)(id - kMidiParamBase);
                for (int32 k = 0; k < pts; ++k)
                    if (entered && q->getPoint(k, offset, v) == kResultOk) pushController(slot, offset, clamp01(v));
                continue;
            }
            const bool isBypass = isBypassParam(id);
            if (!isBypass && !isCoreParam(id)) continue;
            const int lane = isBypass ? kBypassLane : (int)id;
            if (!isBypass) {
                if (!ms) ms = nowMs() | 1u;
                autoMs_[id].store(ms, std::memory_order_relaxed);
            }
            const bool stepped = isBypass || core->info((int)id).stepCount > 0;
            const float cur = isBypass ? (render_.bypass() ? 1.f : 0.f) : core->param((int)id);
            if (n > 0 && lanes_.begin(lane, stepped, cur, pts)) {
                for (int32 k = 0; k < pts; ++k)
                    if (q->getPoint(k, offset, v) == kResultOk) lanes_.point(offset, (float)v);
                lanes_.end();
            } else if (q->getPoint(pts - 1, offset, v) == kResultOk) {
                setLaneValue(lane, (float)v); // flush call (or no room): the last value counts
            }
        }
    }

    void pushController(int slot, int offset, double v) {
        midiVals_[slot].store((float)v, std::memory_order_relaxed);
        MidiEvent m{};
        m.offset = offset;
        const int16 cc = kMidiCtrl[slot].cc;
        if (cc == kPitchBend) {
            const int b = (int)std::lround(v * 16383.0); // 0.5 and 8192 / 16383 both give 8192 = no bend
            m.status = 0xE0; m.data1 = (uint8_t)(b & 0x7F); m.data2 = (uint8_t)(b >> 7);
        } else if (cc == kAfterTouch) {
            m.status = 0xD0; m.data1 = (uint8_t)std::lround(v * 127.0);
        } else {
            m.status = 0xB0; m.data1 = (uint8_t)cc; m.data2 = (uint8_t)std::lround(v * 127.0);
        }
        midi_.push(m);
    }

    void collectEvents(IEventList* el) {
        if (!el) return;
        const int32 n = el->getEventCount();
        for (int32 i = 0; i < n; ++i) {
            Event e{};
            if (el->getEvent(i, e) != kResultOk || e.busIndex != 0) continue;
            MidiEvent m{};
            m.offset = e.sampleOffset;
            if (e.type == Event::kNoteOnEvent) {
                const NoteOnEvent& o = e.noteOn;
                if (o.pitch < 0 || o.pitch > 127) continue;
                // very soft is still a note; only 0 means off
                const int vel = o.velocity > 0.f ? std::min(127, std::max(1, (int)std::lround(o.velocity * 127.f))) : 0;
                if (o.noteId != -1) idPitch_[(uint32_t)o.noteId & (kIdSlots - 1)] = IdPitch{o.noteId, (int16)o.pitch, (int16)(o.channel & 15)};
                m.status = (uint8_t)(0x90 | (o.channel & 0x0F));
                m.data1 = (uint8_t)o.pitch;
                m.data2 = (uint8_t)vel;
            } else if (e.type == Event::kNoteOffEvent) {
                const NoteOffEvent& o = e.noteOff;
                int pitch = o.pitch, ch = o.channel & 15;
                if (pitch < 0 || pitch > 127) { // addressed by note ID only
                    const IdPitch& ip = idPitch_[(uint32_t)o.noteId & (kIdSlots - 1)];
                    if (o.noteId == -1 || ip.id != o.noteId || ip.pitch < 0) continue;
                    pitch = ip.pitch;
                    ch = ip.channel;
                }
                m.status = (uint8_t)(0x80 | ch);
                m.data1 = (uint8_t)pitch;
                m.data2 = (uint8_t)std::min(127, std::max(0, (int)std::lround(o.velocity * 127.f)));
            } else {
                continue;
            }
            midi_.push(m);
        }
    }

    void renderBlock(ProcessData& data, bool entered) {
        const int32 n = data.numSamples;
        Transport t;
        if (const ProcessContext* pc = data.processContext) {
            if ((pc->state & ProcessContext::kTempoValid) && pc->tempo > 0 && pc->tempo < 1e5) { t.bpm = pc->tempo; t.valid = true; }
            if ((pc->state & ProcessContext::kProjectTimeMusicValid) && std::isfinite(pc->projectTimeMusic)) t.ppq = pc->projectTimeMusic;
            t.playing = (pc->state & ProcessContext::kPlaying) != 0;
            if ((pc->state & ProcessContext::kTimeSigValid) && pc->timeSigNumerator > 0 && pc->timeSigDenominator > 0) {
                t.tsNum = pc->timeSigNumerator; t.tsDen = pc->timeSigDenominator;
            }
            if ((pc->state & ProcessContext::kBarPositionValid) && std::isfinite(pc->barPositionMusic)) { t.barPpq = pc->barPositionMusic; t.barValid = true; }
            if ((pc->state & ProcessContext::kCycleActive) && (pc->state & ProcessContext::kCycleValid) && std::isfinite(pc->cycleStartMusic) &&
                std::isfinite(pc->cycleEndMusic) && pc->cycleEndMusic > pc->cycleStartMusic) {
                t.loopStart = pc->cycleStartMusic; t.loopEnd = pc->cycleEndMusic; t.looping = true;
            }
        }
        const float *inL = nullptr, *inR = nullptr;
        if (data.numInputs > 0 && data.inputs && data.inputs[0].numChannels > 0 && data.inputs[0].channelBuffers32) {
            const AudioBusBuffers& ib = data.inputs[0];
            inL = ib.channelBuffers32[0];
            inR = ib.numChannels > 1 ? ib.channelBuffers32[1] : inL;
        }
        float *outL = nullptr, *outR = nullptr;
        AudioBusBuffers* ob = data.numOutputs > 0 && data.outputs && data.outputs[0].numChannels > 0 && data.outputs[0].channelBuffers32
                                  ? &data.outputs[0] : nullptr;
        if (ob) {
            outL = ob->channelBuffers32[0];
            outR = ob->numChannels > 1 ? ob->channelBuffers32[1] : nullptr;
        }
        // also without outputs: notes, tails and the bypass delay have to move on
        render_.render(inL, inR, outL, outR, n, t, instrument ? &midi_ : nullptr, &lanes_, this, entered);
        if (!ob) return;
        uint64 silent = 0;
        for (int32 c = 0; c < ob->numChannels; ++c) {
            float* b = ob->channelBuffers32[c];
            if (c >= 2 && b) std::memset(b, 0, sizeof(float) * (size_t)n);
            bool quiet = true;
            for (int32 i = 0; b && quiet && i < n; ++i) quiet = b[i] == 0.f;
            if (quiet && c < 64) silent |= (uint64)1 << c;
        }
        ob->silenceFlags = silent;
    }

    static const int kIdSlots = 1024;
    struct IdPitch { int32 id; int16 pitch, channel; };

    IComponentHandler* handler_ = nullptr;
    hosting::HostRenderer render_;
    hosting::ParamLanes lanes_;
    hosting::MidiQueue midi_;
    IdPitch idPitch_[kIdSlots];
    std::atomic<float> midiVals_[kNumMidiParams];
    std::unique_ptr<std::atomic<uint32_t>[]> autoMs_; // when automation last reached parameter i (0 = never)
    std::atomic<bool> active_{false}, latencyPending_{false};
    std::atomic<std::thread::id> audioThread_{std::thread::id()};
    bool inSetup_ = false, monoIn_ = false, monoOut_ = false;
};

// ---------------------------------------------------------------- view implementation
Vst3View::Vst3View(Vst3Plugin* owner) : owner_(owner) { owner_->addRef(); }
Vst3View::~Vst3View() {
    closeEditor();
    owner_->release();
}

// Size of a new window: what the host window was dragged to, else the user's choice. A host content scale (Windows
// display scaling) enlarges the default size only; a size the user picked is taken literally.
float Vst3View::startScale() const {
    if (owner_->viewScale > 0.f) return owner_->viewScale;
    const float p = gui::preferredScale();
    return p == 2.f ? p * contentScale_ : p;
}
void Vst3View::sizeAt(float scale, int& w, int& h) const {
    owner_->core->editorSize(w, h); // at scale 2
    w = (int)std::lround(w * scale * 0.5f);
    h = (int)std::lround(h * scale * 0.5f);
    gui::constrainSize(w, h);
}

tresult PLUGIN_API Vst3View::attached(void* parent, FIDString type) {
    if (isPlatformTypeSupported(type) != kResultTrue || !parent) return kResultFalse;
    closeEditor();
    editor_ = owner_->core->createEditor();
    if (!editor_) return kResultFalse;
    int w = 0, h = 0, w2 = 0, h2 = 0;
    sizeAt(startScale(), w, h);
    owner_->core->editorSize(w2, h2);
    editor_->setHost(this);
    editor_->setSession(owner_->guiSession);
    owner_->guiSession = editor_->session();
    editor_->setScale(w2 > 0 ? 2.f * (float)w / (float)w2 : 2.f);
    if (!editor_->open(parent)) { delete editor_; editor_ = nullptr; return kResultFalse; }
    attachLoop();
    return kResultOk;
}

void Vst3View::closeEditor() {
    detachLoop();
    if (!editor_) return;
    gui::Editor* e = editor_;
    editor_ = nullptr; // calls that arrive while the window goes away find no editor
    e->close();
    e->setHost(nullptr);
    delete e;
}

tresult PLUGIN_API Vst3View::removed() {
    closeEditor();
    return kResultOk;
}

tresult PLUGIN_API Vst3View::setFrame(IPlugFrame* frame) {
    frame_ = frame; // not owned (the frame owns us)
    if (!frame_) detachLoop();
    else if (editor_) attachLoop(); // hosts that set the frame after attached()
    return kResultOk;
}

#if SMTG_OS_LINUX
// Linux has no per-window message loop: the host's run loop watches our X11 connection and drives the
// frame timer. Without a run loop the window still opens, it just does not move.
void Vst3View::attachLoop() {
    if (loop_ || !editor_) return;
    void* p = nullptr;
    if (frame_ && frame_->queryInterface(Linux::IRunLoop_iid, &p) == kResultOk && p) loop_ = (Linux::IRunLoop*)p;
    else if (owner_->hostContext && owner_->hostContext->queryInterface(Linux::IRunLoop_iid, &p) == kResultOk && p) loop_ = (Linux::IRunLoop*)p;
    if (!loop_) { editor_->onTick(); return; } // at least draw it once
    const int fd = editor_->pollFd();
    fdOn_ = fd >= 0 && loop_->registerEventHandler(static_cast<Linux::IEventHandler*>(this), fd) == kResultOk;
    timerOn_ = loop_->registerTimer(static_cast<Linux::ITimerHandler*>(this), 33) == kResultOk;
}
void Vst3View::detachLoop() {
    if (!loop_) return;
    Linux::IRunLoop* l = loop_;
    loop_ = nullptr;
    if (timerOn_) l->unregisterTimer(static_cast<Linux::ITimerHandler*>(this));
    if (fdOn_) l->unregisterEventHandler(static_cast<Linux::IEventHandler*>(this));
    timerOn_ = fdOn_ = false;
    l->release();
}
#else
void Vst3View::attachLoop() {}
void Vst3View::detachLoop() {}
#endif

tresult PLUGIN_API Vst3View::getSize(ViewRect* size) {
    if (!size) return kInvalidArgument;
    int w = 0, h = 0;
    if (editor_) { w = editor_->width(); h = editor_->height(); }
    else sizeAt(startScale(), w, h);
    *size = ViewRect(0, 0, w, h);
    return kResultOk;
}
tresult PLUGIN_API Vst3View::checkSizeConstraint(ViewRect* rect) {
    if (!rect) return kInvalidArgument;
    int w = rect->getWidth(), h = rect->getHeight();
    gui::constrainSize(w, h);
    rect->right = rect->left + w;
    rect->bottom = rect->top + h;
    return kResultTrue;
}
tresult PLUGIN_API Vst3View::onSize(ViewRect* size) {
    if (!size) return kInvalidArgument;
    const int w = size->getWidth(), h = size->getHeight();
    if (w <= 0 || h <= 0) return kResultFalse;
    if (!editor_) { // a host that restores the window size before it attaches
        int cw = w, ch = h, sw = 0, sh = 0, bw = 0, bh = 0;
        gui::constrainSize(cw, ch);
        sizeAt(startScale(), sw, sh);
        owner_->core->editorSize(bw, bh); // at scale 2
        if (cw != sw && bw > 0) owner_->viewScale = 2.f * (float)cw / (float)bw;
        return kResultOk;
    }
    if ( (w != editor_->width() || h != editor_->height())) {
        editor_->resizeTo(w, h);
        if (editor_) owner_->viewScale = editor_->scale();
    }
    return kResultOk;
}
bool Vst3View::requestResize(int w, int h) {
    // The GUI has stored this choice for all plugins, so it replaces what the host window was dragged to.
    // On a scaled display an explicit "2x" differs from the default and is remembered here.
    int bw = 0, bh = 0;
    owner_->core->editorSize(bw, bh); // at scale 2
    owner_->viewScale = contentScale_ != 1.f && bw > 0 ? 2.f * (float)w / (float)bw : 0.f;
    const float keep = owner_->viewScale;
    if (!frame_) return false;
    addRef();
    ViewRect r(0, 0, w, h);
    const bool ok = frame_->resizeView(this, &r) == kResultOk;
    if (ok && editor_) { // hosts normally call onSize() from resizeView(); not all do
        if (editor_->width() != w || editor_->height() != h) editor_->resizeTo(w, h);
    }
    owner_->viewScale = keep; // onSize() took the new size for a dragged one
    release();
    return ok;
}
tresult PLUGIN_API Vst3View::setContentScaleFactor(ScaleFactor factor) {
    if (!(factor >= 0.5f && factor <= 8.f)) return kResultFalse;
    const bool changed = factor != contentScale_;
    contentScale_ = factor;
    if (!changed || !editor_ || gui::preferredScale() != 2.f) return kResultTrue;
    int w = 0, h = 0;
    sizeAt(gui::preferredScale() * factor, w, h);
    if (w != editor_->width()) requestResize(w, h);
    owner_->viewScale = 0.f; // still the default size
    return kResultTrue;
}

// ---------------------------------------------------------------- factory
class Factory : public IPluginFactory3 {
public:
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (sameIID(iid, FUnknown_iid) || sameIID(iid, IPluginFactory_iid) || sameIID(iid, IPluginFactory2_iid) ||
            sameIID(iid, IPluginFactory3_iid)) {
            *obj = this;
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }

    tresult PLUGIN_API getFactoryInfo(PFactoryInfo* info) override {
        if (!info) return kInvalidArgument;
        const PluginDescriptor& d = pluginDescriptor();
        *info = {};
        copyAscii(info->vendor, d.vendor, PFactoryInfo::kNameSize);
        copyAscii(info->url, d.url, PFactoryInfo::kURLSize);
        info->flags = PFactoryInfo::kUnicode;
        return kResultOk;
    }
    int32 PLUGIN_API countClasses() override { return 1; }
    tresult PLUGIN_API getClassInfo(int32 index, PClassInfo* info) override {
        if (index != 0 || !info) return kInvalidArgument;
        const PluginDescriptor& d = pluginDescriptor();
        *info = {};
        makeTUID(info->cid, d.vst3Uid);
        info->cardinality = PClassInfo::kManyInstances;
        copyAscii(info->category, kVstAudioEffectClass, PClassInfo::kCategorySize);
        copyAscii(info->name, d.name, PClassInfo::kNameSize);
        return kResultOk;
    }
    tresult PLUGIN_API getClassInfo2(int32 index, PClassInfo2* info) override {
        if (index != 0 || !info) return kInvalidArgument;
        const PluginDescriptor& d = pluginDescriptor();
        *info = {};
        makeTUID(info->cid, d.vst3Uid);
        info->cardinality = PClassInfo::kManyInstances;
        copyAscii(info->category, kVstAudioEffectClass, PClassInfo::kCategorySize);
        copyAscii(info->name, d.name, PClassInfo::kNameSize);
        copyAscii(info->subCategories, d.vst3Category, PClassInfo2::kSubCategoriesSize);
        copyAscii(info->vendor, d.vendor, PClassInfo2::kVendorSize);
        copyAscii(info->version, d.version, PClassInfo2::kVersionSize);
        copyAscii(info->sdkVersion, kVstVersionString, PClassInfo2::kVersionSize);
        return kResultOk;
    }
    tresult PLUGIN_API getClassInfoUnicode(int32 index, PClassInfoW* info) override {
        if (index != 0 || !info) return kInvalidArgument;
        const PluginDescriptor& d = pluginDescriptor();
        *info = {};
        makeTUID(info->cid, d.vst3Uid);
        info->cardinality = PClassInfo::kManyInstances;
        copyAscii(info->category, kVstAudioEffectClass, PClassInfo::kCategorySize);
        toStr16(info->name, d.name, PClassInfo::kNameSize);
        copyAscii(info->subCategories, d.vst3Category, PClassInfo2::kSubCategoriesSize);
        toStr16(info->vendor, d.vendor, PClassInfo2::kVendorSize);
        toStr16(info->version, d.version, PClassInfo2::kVersionSize);
        toStr16(info->sdkVersion, kVstVersionString, PClassInfo2::kVersionSize);
        return kResultOk;
    }
    tresult PLUGIN_API setHostContext(FUnknown*) override { return kResultOk; }
    tresult PLUGIN_API createInstance(FIDString cid, FIDString iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        *obj = nullptr;
        if (!cid || !iid) return kInvalidArgument;
        TUID mine;
        makeTUID(mine, pluginDescriptor().vst3Uid);
        if (!sameIID(cid, mine)) return kNoInterface;
        Vst3Plugin* p = new Vst3Plugin();
        const tresult r = p->queryInterface(iid, obj);
        p->release(); // queryInterface took its own reference
        return r;
    }
};

Factory gFactory;

} // namespace

extern "C" {
SMTG_EXPORT_SYMBOL IPluginFactory* PLUGIN_API GetPluginFactory() { return &gFactory; }
#if SMTG_OS_WINDOWS
SMTG_EXPORT_SYMBOL bool InitDll() { return true; }
SMTG_EXPORT_SYMBOL bool ExitDll() { return true; }
#else
SMTG_EXPORT_SYMBOL bool ModuleEntry(void*) { return true; }
SMTG_EXPORT_SYMBOL bool ModuleExit() { return true; }
#endif
}
