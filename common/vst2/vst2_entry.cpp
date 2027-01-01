// Generic VST 2.4 wrapper around PluginCore (clean-room ABI declaration, no SDK needed). Windows and Linux.
// State is exchanged through plain parameters (no chunks) for maximum host compatibility.
// The audio path (buffers, bypass, MIDI queue) lives in common/core/host_engine.h.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include "../core/host_engine.h"
#include "../core/plugin_core.h"
#include "../gui/pixel_gui.h"

namespace {

struct AEffect;
typedef intptr_t (*audioMasterCallback)(AEffect*, int32_t, int32_t, intptr_t, void*, float);

struct AEffect {
    int32_t magic;
    intptr_t (*dispatcher)(AEffect*, int32_t, int32_t, intptr_t, void*, float);
    void (*process)(AEffect*, float**, float**, int32_t);
    void (*setParameter)(AEffect*, int32_t, float);
    float (*getParameter)(AEffect*, int32_t);
    int32_t numPrograms, numParams, numInputs, numOutputs, flags;
    intptr_t resvd1, resvd2;
    int32_t initialDelay, realQualities, offQualities;
    float ioRatio;
    void* object;
    void* user;
    int32_t uniqueID, version;
    void (*processReplacing)(AEffect*, float**, float**, int32_t);
    void (*processDoubleReplacing)(AEffect*, double**, double**, int32_t);
    char future[56];
};

struct ERect { int16_t top, left, bottom, right; };

enum { effFlagsHasEditor = 1 << 0, effFlagsCanReplacing = 1 << 4, effFlagsIsSynth = 1 << 8 };

// events (VST 2.4 layout)
struct VstEvent { int32_t type, byteSize, deltaFrames, flags; char data[16]; };
struct VstMidiEvent {
    int32_t type, byteSize, deltaFrames, flags, noteLength, noteOffset;
    char midiData[4];
    char detune, noteOffVelocity, reserved1, reserved2;
};
struct VstEvents { int32_t numEvents; intptr_t reserved; VstEvent* events[2]; };
const int32_t kVstMidiType = 1;

struct VstTimeInfo {
    double samplePos, sampleRate, nanoSeconds, ppqPos, tempo, barStartPos, cycleStartPos, cycleEndPos;
    int32_t timeSigNumerator, timeSigDenominator, smpteOffset, smpteFrameRate, samplesToNextClock, flags;
};
enum { kVstTransportPlaying = 1 << 1, kVstTransportCycleActive = 1 << 2, kVstPpqPosValid = 1 << 9, kVstTempoValid = 1 << 10,
       kVstBarsValid = 1 << 11, kVstCyclePosValid = 1 << 12, kVstTimeSigValid = 1 << 13 };
enum {
    effOpen = 0, effClose = 1, effSetProgram = 2, effGetProgram = 3, effSetProgramName = 4,
    effGetProgramName = 5, effGetParamLabel = 6, effGetParamDisplay = 7, effGetParamName = 8,
    effProcessEvents = 25, effSetSampleRate = 10, effSetBlockSize = 11, effMainsChanged = 12,
    effEditGetRect = 13, effEditOpen = 14, effEditClose = 15, effEditIdle = 19,
    effCanBeAutomated = 26, effString2Parameter = 27, effGetProgramNameIndexed = 29, effGetPlugCategory = 35,
    effSetBypass = 44,
    effGetEffectName = 45, effGetVendorString = 47, effGetProductString = 48,
    effGetVendorVersion = 49, effCanDo = 51, effGetTailSize = 52, effGetVstVersion = 58,
};
enum {
    audioMasterAutomate = 0, audioMasterGetTime = 7, audioMasterIOChanged = 13, audioMasterSizeWindow = 15,
    audioMasterGetCurrentProcessLevel = 23,
    audioMasterUpdateDisplay = 42, audioMasterBeginEdit = 43, audioMasterEndEdit = 44,
};
const int kVstProcessLevelOffline = 4;

// The VST2 header says 8 characters for parameter texts, but hosts have offered (at least) 24-byte buffers for
// 20 years and most plugins rely on it. Eight would cut "Toy Wavetable" and even "+12.0 dB".
const size_t kParamText = 24;

void copyStr(void* dst, const char* src, size_t max) {
    char* d = (char*)dst;
    size_t i = 0;
    for (; i + 1 < max && src[i]; ++i) d[i] = src[i];
    d[i] = 0;
}

// Hosts show "display label", so a unit inside the text ("+12.0 dB", "350 ms") moves to the label.
void splitText(const PluginCore& c, int i, char* value, char* label, size_t n) {
    char t[48];
    c.formatParam(i, c.param(i), t, sizeof t);
    const char* unit = "";
    if (hosting::startsNumeric(t)) {
        char* sp = std::strrchr(t, ' ');
        const char* own = c.info(i).unit;
        if (own && own[0]) unit = own;
        else if (sp && sp[1] && !hosting::startsNumeric(sp + 1) && std::strlen(sp + 1) <= 4) { *sp = 0; unit = sp + 1; }
    }
    if (value) copyStr(value, t, n);
    if (label) copyStr(label, unit, 8);
}

struct Vst2Plugin : HostLink, gui::EditorHost {
    AEffect fx;
    audioMasterCallback master = nullptr;
    PluginCore* core = nullptr;
    gui::Editor* editor = nullptr;
    std::shared_ptr<gui::EditorSession> guiSession; // undo and A/B survive closing the window
    ERect rect{0, 0, 0, 0};
    bool instrument = false;
    hosting::HostRenderer render;
    hosting::MidiQueue midi; // filled by effProcessEvents, consumed by the next process call
    std::chrono::steady_clock::time_point lastTick{};

    ~Vst2Plugin() override { closeEditor(); delete core; }

    void beginEdit(int i) override { master(&fx, audioMasterBeginEdit, i, 0, nullptr, 0.f); }
    void performEdit(int i, float v) override { master(&fx, audioMasterAutomate, i, 0, nullptr, v); }
    void endEdit(int i) override { master(&fx, audioMasterEndEdit, i, 0, nullptr, 0.f); }
    void updateDisplay() override { master(&fx, audioMasterUpdateDisplay, 0, 0, nullptr, 0.f); }
    // latencyChanged(): latency only depends on the sample rate; syncLatency() runs after every prepare

    void syncLatency() {
        const int lat = core->latencySamples();
        if (lat != fx.initialDelay) {
            fx.initialDelay = lat;
            master(&fx, audioMasterIOChanged, 0, 0, nullptr, 0.f);
        }
    }
    void prepare(double fs, int maxBlock) {
        render.prepare(fs, maxBlock);
        syncLatency();
    }
    void setRect(int w, int h) {
        rect = ERect{0, 0, (int16_t)std::min(h, 32767), (int16_t)std::min(w, 32767)};
    }

    // ---- editor
    bool openEditor(void* parent) {
        closeEditor();
        editor = core->createEditor();
        if (!editor) return false;
        editor->setHost(this);
        editor->setSession(guiSession);
        guiSession = editor->session();
        editor->setScale(gui::preferredScale());
        if (!editor->open(parent)) { delete editor; editor = nullptr; return false; }
        setRect(editor->width(), editor->height());
        lastTick = {};
        idle();
        return true;
    }
    void closeEditor() {
        if (!editor) return;
        gui::Editor* e = editor;
        editor = nullptr;
        e->close();
        e->setHost(nullptr);
        delete e;
    }
    bool requestResize(int w, int h) override { // the user picked another size inside the plugin
        if (!master(&fx, audioMasterSizeWindow, w, h, nullptr, 0.f)) return false;
        if (editor && (editor->width() != w || editor->height() != h)) editor->resizeTo(w, h);
        setRect(w, h);
        return true;
    }
    // Linux: the host's idle calls (any rate) drive the window's events and its ~30 Hz frames
    void idle() {
#if !defined(_WIN32)
        if (!editor) return;
        const auto now = std::chrono::steady_clock::now();
        if (now - lastTick >= std::chrono::milliseconds(30)) { lastTick = now; editor->onTick(); }
        else editor->onFdReadable();
#endif
    }
};

Vst2Plugin* self(AEffect* e) { return (Vst2Plugin*)e->object; }

intptr_t dispatcher(AEffect* e, int32_t op, int32_t idx, intptr_t val, void* ptr, float opt) {
    Vst2Plugin* p = self(e);
    PluginCore* c = p->core;
    const PluginDescriptor& d = pluginDescriptor();
    const bool validParam = idx >= 0 && idx < c->numParams();
    switch (op) {
    case effOpen: return 0;
    case effClose:
        delete p;
        return 1;
    case effSetProgram: c->loadProgram((int)val); return 0;
    case effGetProgram: return c->currentProgram();
    case effSetProgramName: return 0;
    case effGetProgramName: if (ptr) copyStr(ptr, c->programName(c->currentProgram()), 24); return 0;
    case effGetProgramNameIndexed:
        if (ptr && idx >= 0 && idx < c->numPrograms()) { copyStr(ptr, c->programName(idx), 24); return 1; }
        return 0;
    case effGetParamLabel: if (ptr && validParam) splitText(*c, idx, nullptr, (char*)ptr, 8); return 0;
    case effGetParamDisplay: if (ptr && validParam) splitText(*c, idx, (char*)ptr, nullptr, kParamText); return 0;
    case effGetParamName: if (ptr && validParam) copyStr(ptr, c->info(idx).name, kParamText); return 0;
    case effString2Parameter: { // ptr null: only asks whether typing works
        if (!validParam) return 0;
        if (!ptr) return 1;
        double v = 0;
        if (!hosting::valueFromText(*c, idx, (const char*)ptr, v)) return 0;
        c->setParam(idx, (float)v);
        return 1;
    }
    case effProcessEvents: {
        const VstEvents* ev = (const VstEvents*)ptr;
        if (!ev || !p->instrument) return 0;
        if (!c->audioEnter()) return 1; // being reconfigured from another thread: everything is reset anyway
        for (int32_t i = 0; i < ev->numEvents; ++i) {
            const VstEvent* e0 = ev->events[i];
            if (!e0 || e0->type != kVstMidiType) continue;
            const VstMidiEvent* me = (const VstMidiEvent*)e0;
            MidiEvent m{};
            m.offset = me->deltaFrames;
            m.status = (uint8_t)me->midiData[0];
            m.data1 = (uint8_t)me->midiData[1];
            m.data2 = (uint8_t)me->midiData[2];
            const int t = m.type();
            if (t < 0x80 || t == 0xF0) continue;
            p->midi.push(m);
        }
        c->audioLeave();
        return 1;
    }
    case effSetSampleRate:
        if (opt > 0 && (double)opt != p->render.sampleRate()) p->prepare(opt, p->render.maxBlock());
        return 0;
    case effSetBlockSize:
        if (val > 0 && (int)val != p->render.maxBlock()) p->prepare(p->render.sampleRate(), (int)std::min<intptr_t>(val, 1 << 20));
        return 0;
    case effMainsChanged:
        // on or off: events queued before the pause must not sound after it
        if (val) { p->render.reset(&p->midi); p->syncLatency(); }
        else if (PluginCore::ExclusiveScope ex{c}) p->midi.clear();
        return 0;
    case effEditGetRect: {
        if (!p->editor) {
            int w = 0, h = 0;
            c->editorSize(w, h);
            if (w > 0) gui::scaledSize(w, h);
            p->setRect(w, h);
        } else p->setRect(p->editor->width(), p->editor->height());
        if (ptr) *(ERect**)ptr = &p->rect;
        return p->rect.right > 0 ? 1 : 0;
    }
    case effEditOpen: return ptr && p->openEditor(ptr) ? 1 : 0;
    case effEditClose: p->closeEditor(); return 0;
    case effEditIdle: p->idle(); return 0;
    case effCanBeAutomated: return validParam ? 1 : 0;
    case effGetPlugCategory: return p->instrument ? 2 : 1; // synth / effect
    case effSetBypass:
        if (p->instrument) return 0;
        p->render.setBypass(val != 0);
        return 1;
    case effGetEffectName: if (ptr) copyStr(ptr, d.name, 32); return 1;
    case effGetVendorString: if (ptr) copyStr(ptr, d.vendor, 64); return 1;
    case effGetProductString: if (ptr) copyStr(ptr, d.name, 64); return 1;
    case effGetVendorVersion: return d.versionInt;
    case effCanDo: {
        if (!ptr) return 0;
        static const char* const synth[] = {"receiveVstEvents", "receiveVstMidiEvent", "receiveVstTimeInfo", nullptr};
        static const char* const effect[] = {"plugAsChannelInsert", "plugAsSend", "receiveVstTimeInfo", "bypass", nullptr};
        for (const char* const* q = p->instrument ? synth : effect; *q; ++q)
            if (!std::strcmp((const char*)ptr, *q)) return 1;
        return 0;
    }
    case effGetTailSize: { const int t = p->render.tail(); return t > 0 ? t : 1; } // 1 = no tail, 0 = unknown
    case effGetVstVersion: return 2400;
    default: return 0;
    }
}

void setParameter(AEffect* e, int32_t i, float v) { self(e)->core->setParam(i, v); }
float getParameter(AEffect* e, int32_t i) {
    PluginCore* c = self(e)->core;
    return (i >= 0 && i < c->numParams()) ? c->param(i) : 0.f;
}
void processReplacing(AEffect* e, float** in, float** out, int32_t n) {
    Vst2Plugin* p = self(e);
    if (n <= 0) return; // queued events wait for the next block
    p->core->setOffline(p->master(&p->fx, audioMasterGetCurrentProcessLevel, 0, 0, nullptr, 0.f) == kVstProcessLevelOffline);
    Transport tr;
    if (const VstTimeInfo* ti = (const VstTimeInfo*)p->master(&p->fx, audioMasterGetTime, 0,
            kVstPpqPosValid | kVstTempoValid | kVstBarsValid | kVstCyclePosValid | kVstTimeSigValid, nullptr, 0.f)) {
        if ((ti->flags & kVstTempoValid) && ti->tempo > 0 && ti->tempo < 1e5) { tr.bpm = ti->tempo; tr.valid = true; }
        if ((ti->flags & kVstPpqPosValid) && std::isfinite(ti->ppqPos)) tr.ppq = ti->ppqPos;
        tr.playing = (ti->flags & kVstTransportPlaying) != 0;
        if ((ti->flags & kVstTimeSigValid) && ti->timeSigNumerator > 0 && ti->timeSigDenominator > 0) {
            tr.tsNum = ti->timeSigNumerator; tr.tsDen = ti->timeSigDenominator;
        }
        if ((ti->flags & kVstBarsValid) && std::isfinite(ti->barStartPos)) { tr.barPpq = ti->barStartPos; tr.barValid = true; }
        if ((ti->flags & kVstTransportCycleActive) && (ti->flags & kVstCyclePosValid) && std::isfinite(ti->cycleStartPos) &&
            std::isfinite(ti->cycleEndPos) && ti->cycleEndPos > ti->cycleStartPos) {
            tr.loopStart = ti->cycleStartPos; tr.loopEnd = ti->cycleEndPos; tr.looping = true;
        }
    }
    const bool synth = p->instrument, entered = p->core->audioEnter();
    p->render.render(!synth && in ? in[0] : nullptr, !synth && in ? in[1] : nullptr, out ? out[0] : nullptr, out ? out[1] : nullptr,
                     n, tr, synth ? &p->midi : nullptr, nullptr, nullptr, entered);
    if (entered) p->core->audioLeave();
}

} // namespace

#if defined(_WIN32)
#define VST2_EXPORT extern "C" __declspec(dllexport)
#else
#define VST2_EXPORT extern "C" __attribute__((visibility("default")))
#endif

VST2_EXPORT AEffect* VSTPluginMain(audioMasterCallback cb) {
    if (!cb) return nullptr;
    const PluginDescriptor& d = pluginDescriptor();
    Vst2Plugin* p = new Vst2Plugin();
    p->master = cb;
    p->core = createPluginCore();
    p->core->host = p;
    std::memset(&p->fx, 0, sizeof(p->fx));
    AEffect& fx = p->fx;
    fx.magic = 0x56737450; // 'VstP'
    fx.dispatcher = dispatcher;
    fx.process = processReplacing;
    fx.processReplacing = processReplacing;
    fx.setParameter = setParameter;
    fx.getParameter = getParameter;
    fx.numPrograms = p->core->numPrograms() > 0 ? p->core->numPrograms() : 1;
    fx.numParams = p->core->numParams();
    p->instrument = d.isInstrument;
    fx.numInputs = p->instrument ? 0 : 2;
    fx.numOutputs = 2;
    int w = 0, h = 0;
    p->core->editorSize(w, h);
    fx.flags = effFlagsCanReplacing | (w > 0 ? effFlagsHasEditor : 0) | (p->instrument ? effFlagsIsSynth : 0);
    fx.ioRatio = 1.0f;
    fx.object = p;
    fx.uniqueID = d.vst2Id;
    fx.version = d.versionInt;
    p->render.init(p->core, p->instrument);
    p->render.prepare(44100.0, 1024); // hosts read the latency before they set a rate
    fx.initialDelay = p->core->latencySamples();
    return &fx;
}

#if !defined(_WIN32)
// older Linux hosts look for a function called "main"
VST2_EXPORT AEffect* zveltaVst2Main(audioMasterCallback cb) __asm__("main");
VST2_EXPORT AEffect* zveltaVst2Main(audioMasterCallback cb) { return VSTPluginMain(cb); }
#endif
