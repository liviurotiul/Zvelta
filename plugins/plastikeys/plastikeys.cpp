// Plastikeys - 80s home-keyboard / phase-distortion synth. Preset-first: 36 curated patches plus
// 10 macro knobs that tweak the current patch. Parameter 10 is the stepped
// Patch selector (host-saved). Loading a factory program sets Patch + that patch's macro defaults
// (factoryKnob()) and keeps VOLUME. When the host moves Patch alone, knobs that were not moved follow the new
// patch (see Frame); the others stay where they are. Since v1.2: BITE, SPEAKER, OCTAVE, TOUCH and RESPONSE.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <vector>
#include "core/plugin_core.h"
#include "plastikeys_engine.h"
#include "plastikeys_editor.h"

namespace {

using namespace pk;

// pPatchMap ("Compat", v1.1) selects the grid Patch is read on: 1 = the fixed 64-slot grid, 0 = the
// v1.0 23-patch grid, set when a v1.0 project is opened (see legacyValue and patchIndexOf()).
enum { pBright, pSweep, pAttack, pDecay, pRelease, pDetune, pChorus, pCrunch, pSpace, pVolume, pPatch, pPatchMap,
       pBite, pSpeaker, pOctave, pTouch, pResponse, kNumParams };
constexpr int kNumPatches = 36;
static_assert(kNumPatches <= kPatchSteps + 1, "Patch grid full");

// Order = persistent IDs. Append only.
const ParamInfo kParams[kNumParams] = {
    {"Bright", "%", 0.5f, 0, "How bright the patch is: left = darker and rounder, right = brighter and buzzier. Centre = as designed."},
    {"Sweep", "", 0.5f, 0, "How far the tone moves after each note (the phase-distortion sweep). Sounds without a sweep start at 0; turning up adds a tone swell at the start of each note."},
    {"Attack", "", 0.5f, 0, "How fast notes start: right = slower swells, left = faster. Sounds that start at once get a harder pick click on the left."},
    {"Decay", "", 0.5f, 0, "How long the tone and level take to settle after the attack. Left also lowers the held level for punchier notes. Steady sounds start fully right; turn down to make them plucky."},
    {"Release", "", 0.5f, 0, "How long notes ring on after you let go of the key."},
    {"Detune", "", 0.5f, 0, "Thickness: detunes the two oscillator lines and widens them (basses stay mono). Sounds without a detune start at 0 and get a detuned copy; on ring patches it tunes the metallic partner."},
    {"Chorus", "%", 0.5f, 0, "Amount of the 80s chorus / string ensemble, faster and deeper towards the right. Fully left switches it off; the low end always stays dry."},
    {"Crunch", "", 0.5f, 0, "Lo-fi sample-rate and bit reduction, from a cheap home keyboard to a broken toy. Fully left = clean."},
    {"Space", "%", 0.5f, 0, "Room around the sound: reverb plus the tempo-synced echo where the patch has one. Fully left = dry."},
    {"Volume", "", 0.5f, 0, "Output level. Centre = 0 dB. Kept when you change patches, which are matched in loudness."},
    {"Patch", "", 0.0f, kPatchSteps, "The current sound. Click its name on the screen for the full list, or step with the arrows."},
    {"Compat", "", 1.0f, 1, "Not a sound setting. Set by itself when a project from Plastikeys 1.0 opens, so that project's Patch automation keeps choosing the same patches; choosing a patch on the screen switches back to the current list. Leave it alone."},
    {"Bite", "%", 0.0f, 0, "Adds driven mids so the sound cuts through guitars and small speakers. The low end stays as it is. Best on basses."},
    {"Speaker", "%", 0.0f, 0, "Plays the sound through the little speaker of a home keyboard: narrow, boxy and mono, with the cone breaking up at the top."},
    {"Octave", "", 0.5f, 4, "Moves the keyboard by up to two octaves. The basses sound an octave below the key; +1 puts them at written pitch."},
    {"Touch", "%", 0.5f, 0, "How strongly velocity changes level and brightness. Left = every note the same, centre = as designed, right = very dynamic."},
    {"Response", "", 1.0f, 1, "FULL: every knob works over its whole travel, patches are matched in loudness, and aftertouch, CC11 and CC74 are heard. CLASSIC: knobs and levels as in version 1.1; projects made with it open this way. Use the FULL light on the panel to switch: it moves the knobs along."},
};

struct Programs {
    const char* names[kNumPatches];
    float table[kNumPatches * kNumParams];
    Programs() {
        for (int p = 0; p < kNumPatches; ++p) {
            names[p] = patch(p).name;
            float* row = table + p * kNumParams;
            for (int i = 0; i < kNumMacros; ++i) row[i] = factoryKnob(patch(p), i, true);
            row[pPatch] = patchValue(p);
            row[pPatchMap] = 1.0f;
            row[pBite] = patch(p).bite;
            row[pSpeaker] = patch(p).speaker;
            row[pOctave] = 0.5f;
            row[pTouch] = 0.5f;
            row[pResponse] = 1.0f;
        }
    }
};
const Programs& programs() { static const Programs p; return p; }


void fmtTime(char* buf, size_t n, float sec) {
    if (sec < 0.0095f) std::snprintf(buf, n, "%.1f ms", sec * 1000.0f);
    else if (sec < 0.9995f) std::snprintf(buf, n, "%.0f ms", sec * 1000.0f);
    else if (sec < 9.95f) std::snprintf(buf, n, "%.2f s", sec);
    else std::snprintf(buf, n, "%.1f s", sec);
}

// first rising / falling DCA stage of line 1 (for the ATTACK / DECAY readouts)
float firstStage(const EnvDef& e, bool rising) {
    float prev = e.start;
    for (int i = 0; i < e.n; ++i) {
        const bool up = e.st[i].tgt > prev;
        if (up == rising) return e.st[i].ms * 0.001f;
        prev = e.st[i].tgt;
    }
    return -1.0f;
}

// What the parameters alone do not say. FULL starts some knobs somewhere else on every patch, so a knob that
// nobody moved has to be read against the patch it was set for; and a v1.1 project has 24 patches.
struct Frame {
    int patch = 0;          // the patch the knobs were set for
    uint32_t moved = 0;     // knobs moved since the host went to another patch: taken as they stand
    bool v11 = false;       // opened from v1.1 or older and no patch chosen from the list yet
    int prog = 0;           // the program this was written for: another one = a program was loaded since
    uint32_t pack() const { return (uint32_t)patch | moved << 6 | (v11 ? 1u << 18 : 0u) | (uint32_t)prog << 19; }
    static Frame unpack(uint32_t w) {
        Frame f;
        f.patch = std::min((int)(w & 63), kNumPatches - 1);
        f.moved = w >> 6 & 0xFFF;
        f.v11 = (w >> 18 & 1) != 0;
        f.prog = (int)(w >> 19 & 63);
        return f;
    }
};
// the parameters that belong to a patch and differ between patches, as bits of Frame::moved
constexpr int kFollow[11] = {pBright, pSweep, pAttack, pDecay, pRelease, pDetune, pChorus, pCrunch, pSpace, pBite, pSpeaker};
bool same(float a, float b) { return std::fabs(a - b) < 1e-4f; }

class PlastikeysCore : public PluginCore, public PatchLink {
public:
    // No setPresetParam(): currentProgram() is overridden, and the base version then tells the program loaded last.
    PlastikeysCore() : PluginCore(kNumParams, kParams, kNumPatches, programs().names, programs().table) {}

    const char* programCategory(int p) const override { return patch(p).cat; }

    // Old-project compatibility. loadState() calls legacyValue() only for parameters the state does not
    // contain, right after restoring the saved ones. A state without pPatchMap was saved by v1.0, whose
    // Patch value is index / 22. setParam() has snapped it to the 64-slot grid (k = round(i * 63 / 22),
    // exact and invertible since 63 > 22), and Compat = 0 reads it back on the v1.0 grid: round(k * 22 / 63)
    // = i. Patch automation recorded in that project (values i / 22 again) keeps mapping the same way.
    float legacyValue(int i) const override {
        // v1.1 and older: the knobs and levels they were made with; the other new parameters are neutral
        if (i == pPatchMap || i == pResponse) return 0.0f;
        return PluginCore::legacyValue(i);
    }
    // browsing keeps the output level (and does not mark the patch as edited)
    bool presetKeeps(int i) const override { return i == pVolume; }
    // v1.0 projects read Patch on another grid: the menu tick and the host must name the patch that plays
    int currentProgram() const override { return patchIndex(); }

    int patchIndex() const { return patchIndexAt(param(pPatch), frame()); }

    // ---- knobs that follow the patch
    // the value parameter i stands for when it reads v
    float meaning(int i, float v) const {
        const Frame f = frame();
        const int cur = patchIndexAt(param(pPatch), f);
        if (f.patch == cur) return v;
        for (int b = 0; b < 11; ++b)
            if (kFollow[b] == i) return !(f.moved >> b & 1) && same(v, factory(f.patch, i)) ? factory(cur, i) : v;
        return v;
    }
    float meaning(int i) const override { return meaning(i, param(i)); }

    // GUI thread. Writes what the knobs mean into the parameters, so that a knob can be turned from where it is
    // shown. Changes no sound.
    void settle() override {
        Frame f = frame();
        const int cur = patchIndexAt(param(pPatch), f);
        const bool slot = param(pPatchMap) >= 0.5f && !same(param(pPatch), patchValue(cur));
        if (f.patch == cur && !slot) return;
        for (int i : kFollow) { const float v = meaning(i); if (v != param(i)) setParam(i, v); }
        if (slot) setParam(pPatch, patchValue(cur));
        f.patch = cur;
        f.moved = 0;
        frame_.store(f.pack(), std::memory_order_relaxed);
        if (host) host->updateDisplay();
    }
    void chosenFromList() override {
        Frame f = frame();
        f.v11 = false;
        frame_.store(f.pack(), std::memory_order_relaxed);
    }
    void switchResponse() override {
        settle();
        const bool to = !full();
        const PatchDef& P = patch(patchIndex());
        float v[kNumMacros];
        for (int k = 0; k < kNumMacros; ++k) v[k] = convertKnob(P, k, param(k), to);
        auto put = [&](int i, float x) { guiBegin(i); guiSet(i, x); guiEnd(i); };
        put(pResponse, to ? 1.0f : 0.0f);
        for (int k = 0; k < kNumMacros; ++k) if (!same(v[k], param(k))) put(k, v[k]);
    }

    std::vector<uint8_t> extraState() const override {
        const uint32_t w = frame().pack();
        return {1, (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)(w >> 16), (uint8_t)(w >> 24)};
    }
    void setExtraState(const void* data, size_t size) override {
        const uint8_t* d = static_cast<const uint8_t*>(data);
        const int prog = PluginCore::currentProgram();
        Frame f;
        if (size >= 5 && d[0] == 1) f = Frame::unpack((uint32_t)d[1] | (uint32_t)d[2] << 8 | (uint32_t)d[3] << 16 | (uint32_t)d[4] << 24);
        else {   // v1.1 and older wrote no such data
            f.v11 = size == 0 && !full();
            f.prog = prog;
            f.patch = patchIndexAt(param(pPatch), f);
        }
        f.prog = prog;
        frame_.store(f.pack(), std::memory_order_relaxed);
    }

    // double-click returns a macro knob to the *current patch's* default
    float resetValue(int i) const override {
        const int p = patchIndex();
        if ((i >= 0 && i < pPatch) || i == pBite || i == pSpeaker) return factory(p, i);
        return PluginCore::resetValue(i);
    }

    void formatParam(int i, float v, char* buf, size_t n) const override {
        const PatchDef& P = patch(patchIndex());
        v = meaning(i, v);
        MacroVals m;
        if (i >= 0 && i < kNumMacros) {
            float k[kNumMacros];
            for (int q = 0; q < kNumMacros; ++q) k[q] = meaning(q);
            k[i] = v;
            m = computeMacros(P, k, full());
        }
        switch (i) {
        case pBright: std::snprintf(buf, n, "%+.0f", (v - 0.5f) * 200.0f); break;
        case pSweep:
            if (full() ? toneStatic(P) : macro::dcwStatic(P.l1.dcw)) {
                if (m.blip <= 0.0f) std::snprintf(buf, n, "OFF");
                else std::snprintf(buf, n, "BLIP %.0f %%", (full() ? 1.0f : 0.6f) * m.blip * 100.0f);
            } else std::snprintf(buf, n, "%.0f %%", v * 200.0f);
            break;
        case pAttack: {
            if (m.snap > 0.0f) { std::snprintf(buf, n, "PICK %.0f %%", m.snap * 100.0f); break; }
            float t = firstStage(P.l1.dca, true);
            if (t < 0) t = 0.0005f;
            fmtTime(buf, n, std::max(macro::attackSec(v, t, full()), 0.0005f));
            break;
        }
        case pDecay: {
            const float t = firstStage(P.l1.dca, false);
            if (t >= 0) fmtTime(buf, n, macro::decaySec(v, t));
            else std::snprintf(buf, n, "S %.0f %%", m.susMul * 100.0f);
            break;
        }
        case pRelease: {
            const float rel = (P.l1.dca.relMs >= 0 ? P.l1.dca.relMs : P.relMs) * 0.001f;
            fmtTime(buf, n, macro::releaseSec(v, rel, full()));
            break;
        }
        case pDetune:
            if (P.lines == LineMode::Ring) std::snprintf(buf, n, "%+.0f ct", m.detCents);
            else if (P.lines == LineMode::Single || (full() && thickable(P))) {
                if (m.dbl <= 0.0f) std::snprintf(buf, n, "OFF");
                else std::snprintf(buf, n, "DBL %.0f ct", m.dblCents);
            } else std::snprintf(buf, n, "%.1f ct", m.detCents);
            break;
        case pChorus: {
            if (m.chorusMix <= 0.0005f) std::snprintf(buf, n, "OFF");
            else std::snprintf(buf, n, "%.0f", (full() ? v : m.chorusMix) * 100.0f);
            break;
        }
        case pCrunch: {
            if (m.crunch <= 1e-4f) { std::snprintf(buf, n, "OFF"); break; }
            const float hz = macro::crunchRateHz(m.crunch);   // LCD fits one value: the rate (bit depth follows it)
            if (hz >= 9950.0f) std::snprintf(buf, n, "%.0f kHz", hz / 1000.0f);
            else std::snprintf(buf, n, "%.1f kHz", hz / 1000.0f);
            break;
        }
        case pSpace:
            if (m.revMix <= 0.0f && m.delayMix <= 0.0f) std::snprintf(buf, n, "DRY");
            else std::snprintf(buf, n, "%.0f", v * (full() && isDry(P) ? 100.0f : 200.0f));
            break;
        case pVolume: {
            const float g = macro::volumeGain(v);
            if (g <= 1e-5f) std::snprintf(buf, n, "-INF");
            else std::snprintf(buf, n, "%+.1f dB", 20.0f * std::log10(g));
            break;
        }
        case pPatch: std::snprintf(buf, n, "%s", patch(patchIndexAt(v, frame())).name); break;
        case pPatchMap: std::snprintf(buf, n, "%s", v >= 0.5f ? "Current" : "V1.0 list"); break;
        case pBite: case pSpeaker:
            if (v <= 0.0f) std::snprintf(buf, n, "OFF");
            else std::snprintf(buf, n, "%.0f", v * 100.0f);
            break;
        case pOctave: {
            const int o = octaveOf(v);
            if (o == 0) std::snprintf(buf, n, "0 oct");
            else std::snprintf(buf, n, "%+d oct", o);
            break;
        }
        case pTouch: std::snprintf(buf, n, "%.0f", v * 200.0f); break;
        case pResponse: std::snprintf(buf, n, "%s", v >= 0.5f ? "FULL" : "CLASSIC"); break;
        default: std::snprintf(buf, n, "%.0f", v * 100.0f); break;
        }
    }

    void prepare(double sampleRate, int maxBlock) override { engine_.prepare(sampleRate, maxBlock); forgetKeys(); }
    void reset() override { engine_.reset(); forgetKeys(); }
    // release, then the echoes, then the room, each down to -60 dB
    int tailSamples() const override {
        const PatchDef& P = patch(patchIndex());
        float k[kNumMacros];
        for (int q = 0; q < kNumMacros; ++q) k[q] = meaning(q);
        const MacroVals m = computeMacros(P, k, full());
        const float rel = std::max(P.l1.dca.relMs, P.l2.dca.relMs) >= 0 ? std::max(P.relMs, std::max(P.l1.dca.relMs, P.l2.dca.relMs)) : P.relMs;
        const float kf = std::exp2(std::max(P.l1.kfA, P.l2.kfA) / 9.0f * 1.5f);   // low keys ring longer
        double s = macro::releaseSec(m.release, rel * 0.001f, full()) * kf + 0.3;
        if (m.revMix > 0.0f) s += m.revRt;
        if (m.delayMix > 0.0f) s += P.delayBeats * (1.0 + std::log(0.001) / std::log(std::max(0.05f, P.delayFb)));   // at 60 bpm
        return (int)(engine_.sampleRate() * std::min(s, 60.0));
    }

    void process(const float* const* in, float* const* out, int n) override {
        (void)in;
        ScopedFlushDenormals ftz;
        followPatch();
        Controls c;
        for (int k = 0; k < kNumMacros; ++k) c.knob[k] = meaning(k);
        c.bite = meaning(pBite);
        c.speaker = meaning(pSpeaker);
        c.touch = param(pTouch);
        c.octave = octaveOf(param(pOctave));
        c.full = full();
        const MidiEvent* ev = midiEvents();
        int nev = numMidiEvents();
        addClick(ev, nev, n);
        engine_.process(ev, nev, transport(), c, patchIndex(), out[0], out[1], n);
    }

    gui::Editor* createEditor() override { return createPlastikeysEditor(this, this, &engine_, &click_); }
    void editorSize(int& w, int& h) const override { plastikeysEditorSize(w, h); }

    pk::Engine& engine() { return engine_; }

private:
    void forgetKeys() { clickKey_ = -1; std::fill(hostKey_, hostKey_ + 128, false); }
    bool full() const { return param(pResponse) >= 0.5f; }
    static int octaveOf(float v) { return (int)(v * 4.0f + 0.5f) - 2; }
    pk::Engine engine_;

    std::atomic<uint32_t> frame_{0};
    Frame frame() const {
        Frame f = Frame::unpack(frame_.load(std::memory_order_relaxed));
        const int prog = PluginCore::currentProgram();
        if (prog != f.prog) { f = Frame(); f.patch = f.prog = prog; }   // a program was loaded: its knobs, its patch
        return f;
    }
    int patchIndexAt(float v, const Frame& f) const {
        const int i = patchIndexOf(v, param(pPatchMap));
        return f.v11 ? std::min(i, kV11Patches - 1) : i;
    }
    float factory(int p, int i) const {
        return i < kNumMacros ? factoryKnob(patch(p), i, full()) : programs().table[p * kNumParams + i];
    }
    // audio thread: notes which knobs moved since the host went to another patch
    void followPatch() {
        uint32_t w = frame_.load(std::memory_order_relaxed);
        Frame f = frame();
        const int cur = patchIndexAt(param(pPatch), f);
        if (f.patch == cur) f.moved = 0;
        else {
            bool all = true;
            for (int b = 0; b < 11; ++b) {
                const float v = param(kFollow[b]);
                if (!same(v, factory(f.patch, kFollow[b]))) f.moved |= 1u << b;
                all = all && same(v, factory(cur, kFollow[b]));
            }
            if (all) { f.patch = cur; f.moved = 0; }
        }
        // lost against a state that is being loaded: that one is right
        if (f.pack() != w) frame_.compare_exchange_strong(w, f.pack(), std::memory_order_relaxed);
    }

    // A key clicked on the screen plays for 0.35 s, mixed into the events of the host.
    std::atomic<uint32_t> click_{0};   // key | velocity << 8, 0 = nothing; the editor writes, process() takes it
    int clickKey_ = -1, clickLeft_ = 0;
    static constexpr int kMaxClickEvents = 512;
    MidiEvent clickEv_[kMaxClickEvents];
    bool hostKey_[128] = {};           // keys the host holds: a click on one of them would end its note
    void trackKeys(const MidiEvent* ev, int nev) {
        for (int i = 0; i < nev; ++i) {
            const int t = ev[i].type(), k = ev[i].data1 & 127;
            if (t == 0x90) hostKey_[k] = ev[i].data2 > 0;
            else if (t == 0x80) hostKey_[k] = false;
            else if (t == 0xB0 && (k == 120 || k == 123)) std::fill(hostKey_, hostKey_ + 128, false);
        }
    }
    void addClick(const MidiEvent*& ev, int& nev, int n) {
        uint32_t want = click_.load(std::memory_order_relaxed) ? click_.exchange(0, std::memory_order_relaxed) : 0;
        if (want && hostKey_[want & 127]) want = 0;
        const MidiEvent* const host = ev;
        const int nHost = nev;
        mixClick(want, ev, nev, n);
        trackKeys(host, nHost);
    }
    void mixClick(uint32_t want, const MidiEvent*& ev, int& nev, int n) {
        if ((!want && clickKey_ < 0) || n <= 0 || nev > kMaxClickEvents - 3) return;
        int k = 0;
        auto put = [&](int offset, uint8_t status, int key, int vel) { clickEv_[k++] = {offset, status, (uint8_t)key, (uint8_t)vel, 0}; };
        if (want) {
            if (clickKey_ >= 0) put(0, 0x80, clickKey_, 0);
            clickKey_ = (int)(want & 127);
            clickLeft_ = (int)(0.35 * engine_.sampleRate());
            put(0, 0x90, clickKey_, (int)std::max(1u, want >> 8 & 127));
        }
        int off = clickLeft_ < n ? clickLeft_ : -1;   // the key comes up in this block
        for (int i = 0; i < nev; ++i) {
            if (off >= 0 && ev[i].offset > off) { put(off, 0x80, clickKey_, 0); off = -1; clickKey_ = -1; }
            // the host plays the clicked key itself: the click ends first, the note is the host's from here on
            if (clickKey_ >= 0 && ev[i].type() == 0x90 && ev[i].data2 > 0 && (ev[i].data1 & 127) == clickKey_) {
                put(ev[i].offset, 0x80, clickKey_, 0);
                off = -1;
                clickKey_ = -1;
            }
            clickEv_[k++] = ev[i];
        }
        if (off >= 0) { put(off, 0x80, clickKey_, 0); clickKey_ = -1; }
        clickLeft_ -= n;
        ev = clickEv_;
        nev = k;
    }
};

} // namespace

const PluginDescriptor& pluginDescriptor() {
    static const PluginDescriptor d = {
        "Plastikeys", PLUGIN_VENDOR, PLUGIN_URL, "1.2.0", 1200,
        ('L' << 24) | ('v' << 16) | ('P' << 8) | 'k',
        {0xB69E4BF1, 0x4F7649D9, 0x89EFE835, 0xF01E598C},
        "Instrument|Synth",
        true,
    };
    return d;
}

PluginCore* createPluginCore() { return new PlastikeysCore(); }

// test access to the engine
pk::Engine* plastikeysEngine(PluginCore* c) { return &static_cast<PlastikeysCore*>(c)->engine(); }
