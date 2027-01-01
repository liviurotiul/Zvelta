// Octopussy - polyphonic octave down and drop tuning for recorded guitar.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include "core/plugin_core.h"
#include "octopussy_dsp.h"
#include "octopussy_editor.h"
#include "octopussy_params.h"

using namespace octo;

namespace {

// Order = persistent IDs. Append only. 0..9 are the v1.0 parameters (unchanged),
// 10..13 the v1.1 panel controls that drive some of them (see octopussy_params.h), 14..17 are new in v1.2.
const ParamInfo kParams[kNumParams] = {
    {"Dry", "%", 0.0f, 0,
     "Level of your original guitar. 0 = only the low voices: you sound like a baritone or Bass VI. Raise it for an octave-blend sound. Put the plugin before the amp: it hears every pick best on a clean guitar."},
    {"Oct -1", "%", 1.0f, 0,
     "Level of the first voice: one octave down, or as many semitones as DROP says. Works on full chords, not just "
     "single notes."},
    {"Oct -2", "%", 0.0f, 0,
     "Level of the second voice, always an octave below the first. Huge sub weight; blend in carefully, it can swamp "
     "the mix."},
    {"Tone", "Hz", 1.0f, 0,
     "Low-pass filter on the low voices. OPEN = full bandwidth. Turn down for a darker, smoother, bass-like tone."},
    {"Formant", "%", 0.6f, 0,
     "Not on the panel (presets set it). Keeps the guitar's body resonances in place, so it sounds like lower "
     "strings instead of slowed-down tape. Acts mostly like a gentle tilt; TONE is the stronger darkening control."},
    {"Attack", "%", 0.3f, 0,
     "Not on the panel: the PUNCH knob sets it (Attack = 50 % x (1 - Punch)). Higher Attack = softer note starts. "
     "Kept so v1.0 sets and their automation play back unchanged."},
    {"Glide", "%", 0.1f, 0,
     "Not on the panel: the LEGATO button sets it (off = 10 %, on = 75 %; the audible switch is at 50 %). "
     "Kept so v1.0 sets and their automation play back unchanged."},
    {"Gate (old)", "dB", 1.0f / 3.0f, 0,
     "Not on the panel: the GATE knob sets it. The v1.0 gate scale (-90..-30 dB), kept so v1.0 sets and their "
     "automation play back unchanged."},
    {"Quality", "", 1.0f, 2,
     "Not on the panel: the HQ button sets it (on = HQ, off = Auto). AUTO = light engine while you play, HQ when "
     "you export. MIX = always the light engine. Latency is always 150 ms."},
    {"Output", "dB", 0.5f, 0,
     "Final output level, from -12 dB to +12 dB."},
    // ---- v1.1 panel controls
    {"Punch", "%", 0.4f, 0,
     "How hard each note starts. More = a sharper, harder pick attack on the low voices. Less = they swell in "
     "softly over up to 30 ms. A string picked again while it rings gets an accent instead of a new start."},
    {"Gate", "dB", 0.085f, 0,
     "Mutes the low voices when your input falls below this level, so hum and string noise don't growl between riffs. "
     "OFF disables it. Typical: about -60 dB on a clean DI, -45..-35 dB after a high-gain amp."},
    {"Legato", "", 0.0f, 1,
     "Off: every pick restarts the low voices cleanly (best for riffs and chugs). On: notes flow into each other, "
     "smoother but slightly smeared."},
    {"HQ", "", 1.0f, 1,
     "On: the high-quality engine all the time, so what you hear is what you export (a bit more CPU). "
     "Off = Auto: a lighter engine while you play, HQ only while you export. Latency is 150 ms either way."},
    // ---- v1.2
    {"Grit", "%", 0.0f, 0,
     "Distorts the low voices only. The deepest lows stay clean; the added harmonics make the voices audible on "
     "small speakers and turn it into a fuzz bass at the top. Your dry guitar is not touched."},
    {"Low Cut", "Hz", 0.0f, 0,
     "Removes lows from the low voices, from 15 Hz (Off) to 250 Hz. Try 30-40 Hz to save headroom, 60-90 Hz to "
     "leave room for a bass player."},
    {"Stereo", "", 0.0f, 1,
     "On: a stereo input (double-tracked guitars, stereo effects) keeps its width in the low voices; anything below "
     "120 Hz stays in the middle. Off: they are mono. No difference on a mono track."},
    {"Drop", "st", 1.0f, 11,
     "How many semitones the first voice goes down. Retunes a recorded guitar: 2 = drop D to drop C, 5 = E to B standard, "
     "12 = an octave. The second voice stays an octave below it. For recorded tracks: the answer comes 150 ms late, too "
     "late for playing live."},
};

const int kNumPrograms = 17;
const char* const kProgramNames[kNumPrograms] = {
    "Baritone", "Bass VI", "Tight Chug", "Octave Blend", "Sub Monster", "Doom Drone",
    // v1.2
    "Eight String", "Drop Wall", "Sludge", "Fuzz Bass", "Organ Pedal", "Ghost Choir", "Synth Stack", "Twin Baritone",
    "Whole Step", "D to B Tuning", "E to B Tuning"};
// group in the preset browser, and one line about the sound (at most 56 characters)
const struct { const char* category; const char* info; } kProgramText[kNumPrograms] = {
    {"DOWNTUNED", "Only the octave: your guitar, one octave lower."},
    {"BASS", "Round and even, like a Bass VI. No dry guitar."},
    {"DOWNTUNED", "The hardest pick attack, for palm mutes and chugs."},
    {"LAYERED", "Your guitar with a darker octave under it."},
    {"LAYERED", "Your guitar over both octaves. A lot of sub bass."},
    {"DOOM", "Both octaves and half the guitar. Notes run together."},
    {"DOWNTUNED", "Hard attack, some grit and a low cut: tight low strings."},
    {"LAYERED", "Guitar and gritty octave, wide on a stereo track."},
    {"DOOM", "Both octaves, dirty and dark, with some guitar on top."},
    {"BASS", "The octave as a fuzz bass. Keeps the deep lows clean."},
    {"AMBIENT", "Two octaves down like organ pedals. Soft and legato."},
    {"AMBIENT", "Slow swells with a low cut, wide on a stereo track."},
    {"LAYERED", "Dark buzzing octave under the guitar, like a synth bass."},
    {"DOWNTUNED", "Two low guitars from a double-tracked stereo track."},
    {"RETUNED", "2 down: E to D standard, drop D to drop C."},
    {"RETUNED", "3 down: D to B standard, drop C to drop A."},
    {"RETUNED", "5 down: E to B standard, drop D to drop A."},
};
// v1.1 preset changes (only affect future preset loads; saved sets keep their own values):
//  - all presets use Quality HQ (new default; latency is the same in every mode)
//  - Tight Chug: Attack .60 -> .05 (PUNCH 90 %); .60 was the least punchy setting measured
//  - Sub Monster: Glide .30 -> .10, so LEGATO plainly reads OFF
//  - Doom Drone: Glide .70 stays (LEGATO reads ON)
// v1.2: the first six keep Grit, Low Cut and Stereo at 0 (a host may restore an old set as "program, then 14 values").
// The view columns (10..13) are derived from these raw values in programTable().
const int kRawParams = 14;
//                        Dry   -1    -2    Tone  Form  Atk   Glide Gate   Qual Out   Grit LowCut Stereo Drop
const float kRawPrograms[kNumPrograms * kRawParams] = {
    /* Baritone     */ 0.0f, 1.0f, 0.0f, 1.00f, 0.60f, 0.30f, 0.10f, 0.333f, 1.f, 0.50f, 0.f, 0.f, 0.f, 1.f,
    /* Bass VI      */ 0.0f, 1.0f, 0.0f, 0.85f, 0.85f, 0.45f, 0.05f, 0.333f, 1.f, 0.50f, 0.f, 0.f, 0.f, 1.f,
    /* Tight Chug   */ 0.0f, 1.0f, 0.0f, 1.00f, 0.60f, 0.05f, 0.00f, 0.500f, 1.f, 0.50f, 0.f, 0.f, 0.f, 1.f,
    /* Octave Blend */ 1.0f, 0.8f, 0.0f, 0.75f, 0.40f, 0.20f, 0.10f, 0.333f, 1.f, 0.45f, 0.f, 0.f, 0.f, 1.f,
    /* Sub Monster  */ 1.0f, 0.6f, 0.5f, 0.45f, 0.00f, 0.30f, 0.10f, 0.333f, 1.f, 0.45f, 0.f, 0.f, 0.f, 1.f,
    /* Doom Drone   */ 0.5f, 1.0f, 0.7f, 0.50f, 0.30f, 0.10f, 0.70f, 0.250f, 1.f, 0.45f, 0.f, 0.f, 0.f, 1.f,
    /* Eight String */ 0.f, 1.f, 0.f, 1.f, 0.8f, 0.f, 0.1f, 0.5f, 1.f, 0.5f, 0.35f, 0.25f, 0.f, 1.f,
    /* Drop Wall    */ 0.7f, 0.9f, 0.f, 0.78f, 0.6f, 0.1f, 0.1f, 0.5f, 1.f, 0.445f, 0.4f, 0.35f, 1.f, 1.f,
    /* Sludge       */ 0.4f, 1.f, 0.35f, 0.56f, 0.4f, 0.2f, 0.1f, 0.5f, 1.f, 0.455f, 0.6f, 0.2f, 0.f, 1.f,
    /* Fuzz Bass    */ 0.f, 1.f, 0.f, 0.63f, 0.3f, 0.05f, 0.1f, 0.5f, 1.f, 0.495f, 0.85f, 0.2f, 0.f, 1.f,
    /* Organ Pedal  */ 0.7f, 0.35f, 1.f, 0.2f, 0.f, 0.25f, 0.75f, 0.333f, 1.f, 0.49f, 0.f, 0.15f, 0.f, 1.f,
    /* Ghost Choir  */ 0.25f, 0.6f, 0.3f, 0.67f, 1.f, 0.5f, 0.75f, 0.333f, 1.f, 0.65f, 0.f, 0.4f, 1.f, 1.f,
    /* Synth Stack  */ 0.6f, 1.f, 0.f, 0.4f, 0.f, 0.1f, 0.1f, 0.333f, 1.f, 0.45f, 0.9f, 0.1f, 0.f, 1.f,
    /* Twin Baritone*/ 0.f, 1.f, 0.f, 1.f, 0.6f, 0.15f, 0.1f, 0.417f, 1.f, 0.52f, 0.25f, 0.2f, 1.f, 1.f,
    // the guitar itself, retuned: its own brightness (high Formant), its own attack, both channels of a stereo track
    /* Whole Step   */ 0.f, 1.f, 0.f, 1.f, 0.8f, 0.05f, 0.1f, 0.333f, 1.f, 0.5f, 0.f, 0.f, 1.f, dropValue(2),
    /* D to B       */ 0.f, 1.f, 0.f, 1.f, 0.85f, 0.05f, 0.1f, 0.333f, 1.f, 0.5f, 0.f, 0.f, 1.f, dropValue(3),
    /* E to B       */ 0.f, 1.f, 0.f, 1.f, 0.9f, 0.05f, 0.1f, 0.333f, 1.f, 0.5f, 0.f, 0.f, 1.f, dropValue(5),
};

const float* programTable() {
    static float t[kNumPrograms * kNumParams];
    static bool built = false;
    if (!built) {
        for (int p = 0; p < kNumPrograms; ++p) {
            float* row = t + p * kNumParams;
            const float* src = kRawPrograms + p * kRawParams;
            for (int i = 0; i <= pOut; ++i) row[i] = src[i];
            row[pGrit] = src[10];
            row[pLowCut] = src[11];
            row[pStereo] = src[12];
            row[pDrop] = src[13];
            for (const ViewLink& l : kLinks) row[l.view] = rawToView(l.view, row[l.raw]);
        }
        built = true;
    }
    return t;
}

// The host link the editor talks through (installed in createEditor). A panel control (view) edit
// is also sent to the host as an edit of the hidden parameter it drives, inside the same gesture, so
// the host sees Attack/Glide/Gate/Quality change (an automation lane of the old parameter is shown as
// overridden) and the engine gets the new value at once. Everything else is passed straight through.
class ViewEditLink : public HostLink {
public:
    HostLink* inner = nullptr;
    PluginCore* core = nullptr;
    static int rawOf(int i) {
        for (const ViewLink& l : kLinks)
            if (l.view == i) return l.raw;
        return -1;
    }
    void beginEdit(int i) override {
        inner->beginEdit(i);
        const int r = rawOf(i);
        if (r >= 0) inner->beginEdit(r);
    }
    void performEdit(int i, float v) override {
        inner->performEdit(i, v);
        const int r = rawOf(i);
        if (r < 0) return;
        float rv = core->param(r);
        // a raw value the view already shows (e.g. a preset's Glide .70 under LEGATO on) is kept as is
        if (std::fabs(rawToView(i, rv) - v) > 2e-6f) {
            core->setParam(r, clamp01(viewToRaw(i, v)));
            rv = core->param(r);
        }
        inner->performEdit(r, rv);
    }
    void endEdit(int i) override {
        const int r = rawOf(i);
        if (r >= 0) inner->endEdit(r);
        inner->endEdit(i);
    }
    void latencyChanged() override { inner->latencyChanged(); }
    void updateDisplay() override { inner->updateDisplay(); }
};

class OctopussyCore : public PluginCore {
public:
    OctopussyCore() : PluginCore(kNumParams, kParams, kNumPrograms, kProgramNames, programTable()) {
        for (int k = 0; k < kNumLinks; ++k) { lastView_[k] = param(kLinks[k].view); lastRaw_[k] = param(kLinks[k].raw); }
        lastProgram_ = currentProgram();
        link_.core = this;
    }

    const char* programCategory(int p) const override { return p >= 0 && p < kNumPrograms ? kProgramText[p].category : nullptr; }

    static double gateDb(float v) { return rawGateDb(v); }
    static double outDb(float v) { return -12.0 + 24.0 * v; }

    // A v1.0 state has no views: derive them from the raw values just loaded (sound stays identical).
    float legacyValue(int i) const override {
        for (const ViewLink& l : kLinks)
            if (l.view == i) return rawToView(i, param(l.raw));
        return PluginCore::legacyValue(i);
    }

    // Keep views and raw params in step. Runs on the audio thread at the start of every block; the
    // editor runs it only while no audio blocks arrive (guiFrame), so host automation of a view is
    // always applied at a deterministic block.
    //  - a changed view writes its raw param, a changed raw param re-derives the view (raw wins when
    //    both changed: it is what the engine plays); a pair that already matches is never touched
    //  - a program change (preset load) is the new baseline, so values a host restores after
    //    effSetProgram (VST2 per-parameter restore of a v1.0 set) count as changes and win
    //  - the values recorded as "seen" are the ones read or written here, never a re-read, so a write
    //    from another thread that lands during the sync is seen as a change next time
    //  - a program change that arrives while a view still shows its old value may be a preset or state load that
    //    another thread has only half written: wait for the next block once, or the old view would overwrite the
    //    value just loaded
    void syncViews() {
        if (syncBusy_.exchange(true, std::memory_order_acquire)) return;
        const int prog = currentProgram();
        if (prog != lastProgram_ && !loadPending_) {
            for (int k = 0; k < kNumLinks; ++k) {
                const float u = param(kLinks[k].view);
                if (u == lastView_[k] && u != programValue(prog, kLinks[k].view)) loadPending_ = true;
            }
            if (loadPending_) {
                syncBusy_.store(false, std::memory_order_release);
                return;
            }
        }
        loadPending_ = false;
        if (prog != lastProgram_) {
            lastProgram_ = prog;
            for (int k = 0; k < kNumLinks; ++k) {
                const float pv = programValue(prog, kLinks[k].view), pr = programValue(prog, kLinks[k].raw);
                if (pv >= 0.f && pr >= 0.f) { lastView_[k] = pv; lastRaw_[k] = pr; }
            }
        }
        for (int k = 0; k < kNumLinks; ++k) {
            const int vi = kLinks[k].view, ri = kLinks[k].raw;
            const float u = param(vi), r = param(ri);
            const bool viewMoved = u != lastView_[k], rawMoved = r != lastRaw_[k];
            // already consistent (e.g. both just loaded from a state or a preset): touch nothing, so a raw
            // value is never rewritten by float rounding of the view
            const bool consistent = std::fabs(rawToView(vi, r) - u) <= 2e-6f;
            float seenU = u, seenR = r;
            if (viewMoved && !rawMoved) {
                if (!consistent) { seenR = clamp01(viewToRaw(vi, u)); setParam(ri, seenR); }
            } else if (rawMoved && !consistent) {
                seenU = clamp01(rawToView(vi, r));
                setParam(vi, seenU);
                viewsFollowedRaw_.store(true, std::memory_order_relaxed);
            }
            lastView_[k] = seenU;
            lastRaw_[k] = seenR;
        }
        syncBusy_.store(false, std::memory_order_release);
    }

    // editor frame (GUI thread)
    void guiFrame() {
        const uint32_t b = blocks_.load(std::memory_order_relaxed);
        if (b == guiSeenBlocks_) syncViews(); // audio idle since the last frame: keep the panel in step here
        guiSeenBlocks_ = b;
        // raw automation moved a view: let the host re-read the values (at most about twice a second)
        if (viewsFollowedRaw_.exchange(false, std::memory_order_relaxed)) displayPending_ = true;
        if (framesSinceDisplay_ < 1000) ++framesSinceDisplay_;
        if (displayPending_ && framesSinceDisplay_ >= 15) {
            displayPending_ = false;
            framesSinceDisplay_ = 0;
            if (host) host->updateDisplay();
        }
    }

    // hidden settings the panel cannot show; returns how many, lists them in buf ("ATTACK 60%, ...")
    int hiddenCustom(char* buf, size_t n) const {
        int count = 0;
        size_t len = 0;
        if (buf && n) buf[0] = 0;
        auto add = [&](const char* s) {
            ++count;
            if (!buf || len + 1 >= n) return;
            const int w = std::snprintf(buf + len, n - len, "%s%s", len ? ", " : "", s);
            if (w > 0) len = std::min(n - 1, len + (size_t)w);
        };
        char t[48], v[32];
        if (param(pAttack) > kPunchAttackMax + 1e-4f) {
            formatParam(pAttack, param(pAttack), v, sizeof v);
            std::snprintf(t, sizeof t, "Attack %s%%", v);
            add(t);
        }
        if (!rawGateOff(param(pGate)) && gateDb(param(pGate)) < -80.5) {
            formatParam(pGate, param(pGate), v, sizeof v);
            std::snprintf(t, sizeof t, "Gate %s dB", v);
            add(t);
        }
        const float g = param(pGlide);
        if ((g > kGlideOff + 1e-4f && g < 0.7f - 1e-4f) || g > 0.8f + 1e-4f) {
            formatParam(pGlide, g, v, sizeof v);
            std::snprintf(t, sizeof t, "Glide %s%%", v);
            add(t);
        }
        if ((int)(param(pQuality) * 2.0f + 0.5f) == 1) add("Quality Mix");
        const float pf = programValue(currentProgram(), pFormant);
        if (pf >= 0.f && std::fabs(param(pFormant) - pf) > 0.002f) {
            formatParam(pFormant, param(pFormant), v, sizeof v);
            std::snprintf(t, sizeof t, "Formant %s%%", v);
            add(t);
        }
        return count;
    }

    void formatParam(int i, float v, char* buf, size_t n) const override {
        const bool current = std::fabs(v - param(i)) < 1e-6f; // the value the panel shows right now
        switch (i) {
        case pTone: {
            const double f = toneHz(v);
            if (f <= 0) std::snprintf(buf, n, "Open");
            else if (f >= 1000) std::snprintf(buf, n, "%.1fk", f / 1000.0);
            else std::snprintf(buf, n, "%.0f", f);
            break;
        }
        case pGate:
            if (rawGateOff(v)) std::snprintf(buf, n, "Off"); // same test the DSP uses
            else std::snprintf(buf, n, "%.0f", gateDb(v));
            break;
        case pQuality: {
            const int q = (int)(v * 2.0f + 0.5f);
            std::snprintf(buf, n, "%s", q == 0 ? "Auto" : q == 1 ? "Mix" : "HQ");
            break;
        }
        case pOut: std::snprintf(buf, n, "%+.1f", outDb(v)); break;
        case pPunch: {
            // an old Attack above the PUNCH range reads as a negative punch
            const float a = param(pAttack);
            const double shown = current && a > kPunchAttackMax + 1e-4f ? 1.0 - a / kPunchAttackMax : v;
            std::snprintf(buf, n, "%.0f", shown * 100.0);
            break;
        }
        case pGateView: {
            const float r = param(pGate);
            if (current && !rawGateOff(r) && gateDb(r) < -80.5) std::snprintf(buf, n, "%.0f", gateDb(r)); // old, below range
            else if (gateViewOff(v)) std::snprintf(buf, n, "Off");
            else std::snprintf(buf, n, "%.0f", gateViewDb(v));
            break;
        }
        case pLowCut:
            if (v < 0.005f) std::snprintf(buf, n, "Off");
            else std::snprintf(buf, n, "%.0f", lowCutHz(v));
            break;
        case pDrop: std::snprintf(buf, n, "-%d", dropSemis(v)); break;
        case pStereo:
        case pLegato: std::snprintf(buf, n, "%s", v > 0.5f ? "On" : "Off"); break;
        case pHq:
            if (v > 0.5f) std::snprintf(buf, n, "On");
            else std::snprintf(buf, n, "%s", current && (int)(param(pQuality) * 2.0f + 0.5f) == 1 ? "Mix" : "Auto");
            break;
        default: std::snprintf(buf, n, "%.0f", v * 100.0); break;
        }
    }

    void prepare(double sampleRate, int maxBlock) override {
        const int before = dsp_.latency();
        dsp_.prepare(sampleRate, maxBlock);
        if (dsp_.latency() != before && host) host->latencyChanged();
    }
    void reset() override { dsp_.reset(); }
    int latencySamples() const override { return dsp_.latency(); }
    // the last analysis window rings on for its length after the latency
    int tailSamples() const override { return dsp_.latency() + dsp_.latency() * 2 / 3; }

    // The engine reads the 10 raw parameters of v1.0 and the ones added in v1.2, never the views.
    void process(const float* const* in, float* const* out, int n) override {
        ScopedFlushDenormals ftz;
        blocks_.fetch_add(1, std::memory_order_relaxed);
        syncViews();
        Settings s;
        s.dry = param(pDry);
        s.oct1 = param(pOct1);
        s.oct2 = param(pOct2);
        s.toneHz = (float)toneHz(param(pTone));
        s.formant = param(pFormant);
        s.attack = param(pAttack);
        s.glide = param(pGlide);
        s.gateDb = (float)gateDb(param(pGate));
        const int q = (int)(param(pQuality) * 2.0f + 0.5f);
        s.hq = q == 2 || (q == 0 && offline()); // Auto: HQ while rendering offline
        s.outGain = (float)std::pow(10.0, outDb(param(pOut)) / 20.0);
        s.grit = param(pGrit);
        s.lowCutHz = (float)lowCutHz(param(pLowCut));
        s.stereo = param(pStereo) > 0.5f;
        s.drop = dropSemis(param(pDrop));
        dsp_.process(in[0], in[1], out[0], out[1], n, s);
    }

    gui::Editor* createEditor() override {
        if (host && host != &link_) { link_.inner = host; host = &link_; } // view edits also reach the host as raw edits
        return createOctopussyEditor(this, &dsp_);
    }
    void editorSize(int& w, int& h) const override { octopussyEditorSize(w, h); }

    Octopussy& dsp() { return dsp_; }

private:
    Octopussy dsp_;
    std::atomic<bool> syncBusy_{false};
    float lastView_[kNumLinks] = {}, lastRaw_[kNumLinks] = {};
    int lastProgram_ = 0;
    bool loadPending_ = false;
    std::atomic<uint32_t> blocks_{0};
    std::atomic<bool> viewsFollowedRaw_{false};
    uint32_t guiSeenBlocks_ = 0xFFFFFFFFu; // GUI thread only
    bool displayPending_ = false;
    int framesSinceDisplay_ = 1000;
    ViewEditLink link_;
};

} // namespace

const PluginDescriptor& pluginDescriptor() {
    static const PluginDescriptor d = {
        "Octopussy", PLUGIN_VENDOR, PLUGIN_URL, "1.2.0", 1200,
        ('O' << 24) | ('c' << 16) | ('t' << 8) | 'P',
        {0x46E80FDD, 0x45454729, 0xB06E1D04, 0xA6EEF706},
        "Fx|Pitch Shift",
    };
    return d;
}

PluginCore* createPluginCore() { return new OctopussyCore(); }

// editor + test access
octo::Octopussy* octopussyEngine(PluginCore* c) { return &static_cast<OctopussyCore*>(c)->dsp(); }
void octopussySyncViews(PluginCore* c) { static_cast<OctopussyCore*>(c)->syncViews(); }
void octopussyGuiFrame(PluginCore* c) { static_cast<OctopussyCore*>(c)->guiFrame(); }
int octopussyHiddenCustom(const PluginCore* c, char* buf, size_t n) {
    return static_cast<const OctopussyCore*>(c)->hiddenCustom(buf, n);
}
const char* octopussyPresetInfo(int p) { return p >= 0 && p < kNumPrograms ? kProgramText[p].info : nullptr; }
