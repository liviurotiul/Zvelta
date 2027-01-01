#pragma once
// Format-agnostic plugin core. Every plugin implements one PluginCore subclass plus
// pluginDescriptor()/createPluginCore(); the VST2 and VST3 wrappers in common/ do the rest.
//
// Rules:
//  - parameters are normalized 0..1 everywhere outside the core
//  - parameter indices are the persistent IDs: append new params, never reorder/remove
//  - process() is stereo in / stereo out, may be called in-place, must never allocate or lock
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <memory>
#include <vector>
#include "vendor.h"

namespace gui { class Editor; }

// Plugin symbols never leave the module (a host may load several of our plugins into one process and
// Linux would otherwise merge equally named functions). Only the entry points are exported.
#if defined(__GNUC__) && !defined(_WIN32)
#pragma GCC visibility push(hidden)
#endif

struct ParamInfo {
    const char* name;      // full name ("Harmonics")
    const char* unit;      // unit label ("dB", "Hz", "%", "")
    float defaultValue;    // normalized
    int stepCount;         // 0 = continuous, N = N+1 discrete states
    const char* help = nullptr; // one or two sentences shown as a hover tooltip in the GUI
};

struct PluginDescriptor {
    const char* name;        // product / effect name shown in the host
    const char* vendor;
    const char* url;
    const char* version;     // "1.2.0"
    int32_t versionInt;      // 1020 style, for VST2
    int32_t vst2Id;          // four-char code, unique per plugin, never change after release
    uint32_t vst3Uid[4];     // processor class UID, unique per plugin, never change after release
    const char* vst3Category;// e.g. "Fx|Distortion" or "Instrument|Synth"
    bool isInstrument = false;// true: no audio input, MIDI input, VST2 synth flag
};

// Short MIDI channel message, offset in samples relative to the current process() call.
// Wrappers deliver note on/off, CC (incl. 1 mod wheel, 64 sustain), channel pressure and
// pitch bend (VST3 via IMidiMapping). Note-on with velocity 0 is converted to note-off.
struct MidiEvent {
    int32_t offset;
    uint8_t status;   // 0x80 off, 0x90 on, 0xB0 CC, 0xD0 pressure, 0xE0 bend (| channel)
    uint8_t data1;    // note / CC number / bend LSB / pressure
    uint8_t data2;    // velocity / CC value / bend MSB
    uint8_t pad;
    int type() const { return status & 0xF0; }
    int channel() const { return status & 0x0F; }
    // pitch bend in -1..+1
    float bend() const { return (float)(((int)data2 << 7 | data1) - 8192) / 8192.0f; }
};

// Host transport, refreshed before every process() call (valid=false if the host gave nothing).
struct Transport {
    double bpm = 120.0;
    double ppq = 0.0;     // quarter notes at the first sample of this process() call. The wrapper splits long or automated
                          // host blocks; in the later parts ppq may have passed loopEnd until the host's next block
    bool playing = false;
    bool valid = false;
    // time signature and position of the current bar (quarter notes), if the host sends them
    int tsNum = 4, tsDen = 4;
    double barPpq = 0;    // start of the bar that contains ppq (only when barValid)
    bool barValid = false;
    double loopStart = 0, loopEnd = 0;  // quarter notes, only meaningful while looping
    bool looping = false;
};

// Callbacks from the core/GUI back to the host (implemented by each wrapper).
class HostLink {
public:
    virtual ~HostLink() {}
    virtual void beginEdit(int param) = 0;
    virtual void performEdit(int param, float value) = 0;
    virtual void endEdit(int param) = 0;
    virtual void latencyChanged() {}
    virtual void updateDisplay() {}
};

class PluginCore {
public:
    PluginCore(int numParams, const ParamInfo* infos,
               int numPrograms = 0, const char* const* programNames = nullptr,
               const float* programTable = nullptr /* numPrograms x numParams */);
    virtual ~PluginCore();

    // ---- parameters (thread-safe: GUI/host threads write, audio thread reads)
    int numParams() const { return numParams_; }
    const ParamInfo& info(int i) const { return infos_[i]; }
    float param(int i) const { return params_[i].load(std::memory_order_relaxed); }
    void setParam(int i, float v);
    // value text without unit, e.g. "+3.0"
    virtual void formatParam(int i, float v, char* buf, size_t n) const;
    // value text with unit, upper-case (for the pixel GUI)
    void displayText(int i, char* buf, size_t n) const;
    // value text for hosts: formatParam(v) plus " unit" only when the text is numeric
    // ("80 Hz" but "Open", not "Open Hz")
    void hostText(int i, float v, char* buf, size_t n) const;

    // ---- programs (factory presets)
    int numPrograms() const { return numPrograms_; }
    const char* programName(int p) const;
    // optional grouping for the preset menu ("BASS", "LEAD"...); consecutive programs with the
    // same category become one submenu. nullptr = flat list.
    virtual const char* programCategory(int p) const { (void)p; return nullptr; }
    // value a knob returns to on double-click. Default: ParamInfo::defaultValue. Preset-first synths
    // override it to return the current patch's macro default.
    virtual float resetValue(int i) const { return infos_[i].defaultValue; }
    // value for a parameter that a loaded (older) state does not contain. Default: its defaultValue.
    // Override to keep old sessions sounding the same when a new param defaults to a new behaviour.
    virtual float legacyValue(int i) const { return infos_[i].defaultValue; }
    // Preset-first synths: declare the stepped parameter that selects the patch (program p == patch p).
    // currentProgram() then follows that parameter, so host automation of Patch, the menu tick, the
    // selector and the saved state always agree.
    void setPresetParam(int i) { presetParam_ = i; }
    // Virtual so that a plugin can append patches without moving saved ones: a stepped param is stored as
    // step/stepCount, so raising stepCount from 23 to 31 would turn old sessions into other patches. Instead use a
    // finer grid that contains the old steps (e.g. stepCount 92 = 23 * 4, old patch p at step 4p, new patches on the
    // steps between) and override this with the step -> program map. Must be lock-free (called from any thread).
    virtual int currentProgram() const {
        if (presetParam_ >= 0 && presetParam_ < numParams_ && infos_[presetParam_].stepCount > 0) {
            const int idx = (int)(param(presetParam_) * (float)infos_[presetParam_].stepCount + 0.5f);
            if (idx >= 0 && idx < numPrograms_) return idx;
        }
        return program_.load(std::memory_order_relaxed);
    }
    // stored (normalized) value of param i in factory program p, or -1 if there is no program table.
    // Read-only; the GUI uses it to flag a patch as modified.
    float programValue(int p, int i) const {
        return (programTable_ && p >= 0 && p < numPrograms_ && i >= 0 && i < numParams_) ? programTable_[p * numParams_ + i] : -1.f;
    }
    void loadProgram(int p);
    // true = choosing a preset leaves this parameter alone (the tuning of a guitar, the key of a song), and a changed value
    // does not mark the preset as edited. A new instance still starts with the values of preset 0.
    virtual bool presetKeeps(int i) const { (void)i; return false; }

    // ---- audio
    virtual void prepare(double sampleRate, int maxBlockSize) = 0;
    virtual void reset() = 0;
    virtual void process(const float* const* in, float* const* out, int numSamples) = 0;
    virtual int latencySamples() const { return 0; }
    virtual int tailSamples() const { return 0; }
    // host tells us whether we are rendering offline (export/freeze)
    void setOffline(bool offline) { offline_.store(offline, std::memory_order_relaxed); }
    bool offline() const { return offline_.load(std::memory_order_relaxed); }

    // ---- MIDI + transport (instruments; set by the wrapper right before each process() call)
    void setMidi(const MidiEvent* ev, int n) { midi_ = ev; numMidi_ = n; }
    const MidiEvent* midiEvents() const { return midi_; }
    int numMidiEvents() const { return numMidi_; }
    void setTransport(const Transport& t) { transport_ = t; }
    const Transport& transport() const { return transport_; }

    // ---- state (params + program)
    std::vector<uint8_t> saveState() const;
    bool loadState(const void* data, size_t size);
    // Extra data that is not a parameter (a file path, a list...). Saved after the parameters in a tagged,
    // size-prefixed chunk that older versions ignore. setExtraState runs at the end of every loadState, after the
    // parameters are set and without holding up the audio thread, so it may run next to process(); size 0 = the
    // state has no such chunk (an older version saved it). A whole state must stay below kMaxStateBytes.
    static constexpr size_t kMaxStateBytes = (size_t)64 << 20;
    virtual std::vector<uint8_t> extraState() const { return {}; }
    virtual void setExtraState(const void* data, size_t size) { (void)data; (void)size; }

    // ---- editor (nullptr = no custom GUI)
    virtual gui::Editor* createEditor() { return nullptr; }
    virtual void editorSize(int& w, int& h) const { w = 0; h = 0; }

    // ---- GUI -> host helpers (keep automation/undo in sync)
    HostLink* host = nullptr;
    void guiBegin(int i);
    void guiSet(int i, float v);
    void guiEnd(int i);
    void guiProgram(int p);

    // ---- host bypass (set by the wrapper; the GUI may show it). The wrapper does the bypassing.
    void setHostBypassed(bool b) { bypassed_.store(b, std::memory_order_relaxed); }
    bool hostBypassed() const { return bypassed_.load(std::memory_order_relaxed); }

    // ---- used by the wrappers only: keeps the audio thread and host/GUI threads apart.
    // audioEnter()/audioLeave() bracket everything the wrapper does to the core for one process() call.
    //  - loadState() and loadProgram() write many parameters; while one runs, audioEnter() waits (bounded,
    //    well under 0.2 ms) so a block never renders half of a preset. They wait for a running block to end.
    //  - prepare() and reset() are called inside ExclusiveScope: it waits until a running block has ended, however
    //    long that takes, and audioEnter() returns false while it exists (output silence then), so a host that
    //    reconfigures without stopping the audio cannot crash us. So process() must never wait for the thread that
    //    calls prepare() or reset().
    //  - A call that comes from inside our own process() (same thread) cannot wait for the block to end. Parameters
    //    are written at once; an ExclusiveScope is refused: test it with if (ex) and change nothing if it is false.
    bool audioEnter();
    void audioLeave() {
        audioThread_.store(0, std::memory_order_relaxed);
        audioActive_.store(false, std::memory_order_release);
    }
    struct WriteScope {
        WriteScope(PluginCore* core, bool reconfigure);
        ~WriteScope();
        explicit operator bool() const { return granted_; } // only an ExclusiveScope can be refused
        WriteScope(const WriteScope&) = delete;
        WriteScope& operator=(const WriteScope&) = delete;
    private:
        PluginCore* c_;
        bool reconfig_, owns_ = false, granted_ = true;
    };
    struct ExclusiveScope : WriteScope { explicit ExclusiveScope(PluginCore* core) : WriteScope(core, true) {} };

protected:
    // true once after any param change; the audio thread uses it to recompute coefficients
    bool consumeDirty() { return dirty_.exchange(false, std::memory_order_acq_rel); }
    void markDirty() { dirty_.store(true, std::memory_order_release); }

private:
    int numParams_;
    const ParamInfo* infos_;
    std::unique_ptr<std::atomic<float>[]> params_;
    int numPrograms_;
    const char* const* programNames_;
    const float* programTable_;
    std::atomic<int> program_{0};
    int presetParam_ = -1;
    std::atomic<bool> dirty_{true};
    std::atomic<bool> offline_{false};
    const MidiEvent* midi_ = nullptr;
    int numMidi_ = 0;
    Transport transport_;
    std::atomic<bool> bypassed_{false};

    std::atomic<bool> audioActive_{false}, writing_{false}, reconfig_{false}, writerLock_{false};
    std::atomic<uintptr_t> audioThread_{0}, writerThread_{0}; // who is inside process() / holds writerLock_ (0 = nobody)
};

// Implemented once per plugin.
const PluginDescriptor& pluginDescriptor();
PluginCore* createPluginCore();

// Denormal guard for process(): FTZ + DAZ (x86) / FZ (ARM64) for the scope of the object.
struct ScopedFlushDenormals {
    uint64_t old;
    ScopedFlushDenormals();
    ~ScopedFlushDenormals();
    ScopedFlushDenormals(const ScopedFlushDenormals&) = delete;
    ScopedFlushDenormals& operator=(const ScopedFlushDenormals&) = delete;
};

#if defined(__GNUC__) && !defined(_WIN32)
#pragma GCC visibility pop
#endif
