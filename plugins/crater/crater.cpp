// CRATER: dark hits on a keyboard. Snare bombs, impacts, risers, swells and techno, one sound per note.
#include "crater_core.h"
#include "crater_editor.h"

#include <cstdio>

namespace crater {
namespace {
const ParamInfo kParams[kNumParams] = {
    {"Size", "%", 0.5f, 0, "How big the space behind every sound is, from a tight pit to a cathedral. 50 % is how each sound was designed."},
    {"Dark", "%", 0.5f, 0, "How dark the tails are. On risers: how late the top opens up, and how far."},
    {"Dirt", "%", 0.5f, 0, "Drive on the hits, from clean to filthy. The sub stays clean."},
    {"Tail", "", 0.0f, 5, "The longest a hit may ring, in note values. It fades out softly; turn on GATE to cut it hard. DESIGN leaves every tail as it is. Never makes a hit longer."},
    {"Key", "", 2.0f / 11.0f, 11, "The key of your song. Every sub, body, plate and riser is tuned to it."},
    {"Pump", "%", 0.5f, 0, "How much rumble the rumble kicks have, and how hard Pump Bomb and Machine Pump pump with your tempo. Nothing else ducks."},
    {"Gate", "", 0.0f, 1, "Cuts hits hard at TAIL (a quarter note while TAIL is on DESIGN) and stops risers dead on the bar."},
    {"Sub", "", 1.0f, 1, "Off: no sub layers and nothing below 120 Hz, so CRATER sits on top of your kick and bass."},
    {"Snare", "", 0.0f, 1, "Which snare the bombs are made of: the built-in one, or yours. Drop a WAV on the window to load it. The VST2 version forgets the file when the project is closed: drop it again, or use the VST3."},
    {"Space", "dB", 0.70710678f, 0, "Level of the room and hall against the dry hit. Swells ignore it: they are all space."},
    {"Volume", "dB", 0.70710678f, 0, "Output level."},
    {"Length", "", 2.0f / 3.0f, 3, "How long the risers are. A riser lands this many bars after the bar you start it in. Put the note on the downbeat for the whole riser."},
};
const char* const kPresetNames[kNumPresets] = {"Default", "Tight", "Huge", "Filthy", "Layer", "Bone Dry", "Cathedral", "Broken", "Club", "Abyss"};
} // namespace

//   SIZE   DARK   DIRT   TAIL   KEY        PUMP   GATE  SUB   SNARE SPACE        VOLUME       LENGTH    (KEY, SNARE, LENGTH: only for a new instance, see presetKeeps)
const float kPresetTable[kNumPresets][kNumParams] = {
    {0.50f, 0.50f, 0.50f, 0.0f, 2.f / 11.f, 0.50f, 0.f, 1.f, 0.f, 0.70710678f, 0.70710678f, 2.f / 3.f},
    {0.30f, 0.50f, 0.60f, 0.4f, 2.f / 11.f, 0.50f, 1.f, 1.f, 0.f, 0.70710678f, 0.70710678f, 2.f / 3.f},
    {0.85f, 0.65f, 0.30f, 0.0f, 2.f / 11.f, 0.50f, 0.f, 1.f, 0.f, 0.70710678f, 0.70710678f, 2.f / 3.f},
    {0.50f, 0.60f, 0.95f, 0.0f, 2.f / 11.f, 0.70f, 0.f, 1.f, 0.f, 0.70710678f, 0.70710678f, 2.f / 3.f},
    {0.50f, 0.50f, 0.50f, 0.8f, 2.f / 11.f, 0.50f, 0.f, 0.f, 0.f, 0.56167488f, 0.70710678f, 2.f / 3.f},   // SPACE -4 dB
    {0.10f, 0.35f, 0.55f, 0.6f, 2.f / 11.f, 0.30f, 0.f, 1.f, 0.f, 0.35355339f, 0.70710678f, 2.f / 3.f},   // -12 dB
    {1.00f, 0.30f, 0.20f, 0.0f, 2.f / 11.f, 0.40f, 0.f, 1.f, 0.f, 0.84039647f, 0.66000000f, 2.f / 3.f},   // +3 dB
    {0.25f, 0.15f, 1.00f, 0.4f, 2.f / 11.f, 0.80f, 1.f, 1.f, 0.f, 0.79334870f, 0.64000000f, 2.f / 3.f},   // +2 dB
    {0.60f, 0.45f, 0.75f, 0.8f, 2.f / 11.f, 1.00f, 0.f, 1.f, 0.f, 0.63000000f, 0.70710678f, 2.f / 3.f},   // -2 dB
    {1.00f, 1.00f, 0.35f, 0.0f, 2.f / 11.f, 0.30f, 0.f, 1.f, 0.f, 0.89021218f, 0.66000000f, 2.f / 3.f},   // +4 dB
};

CraterCore::CraterCore() : PluginCore(kNumParams, kParams, kNumPresets, kPresetNames, kPresetTable[0]), engine_(*this) {}

void CraterCore::formatParam(int i, float v, char* b, size_t n) const {
    static const char* const tails[] = {"Design", "1/8", "1/4", "1/2", "1 Bar", "2 Bars"};
    static const char* const keys[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    static const char* const lens[] = {"1 Bar", "2 Bars", "4 Bars", "8 Bars"};
    v = std::min(1.f, std::max(0.f, v));
    switch (i) {
    case P_TAIL: std::snprintf(b, n, "%s", tails[std::lround(v * 5)]); break;
    case P_KEY: std::snprintf(b, n, "%s", keys[std::lround(v * 11)]); break;
    case P_GATE: case P_SUB: std::snprintf(b, n, "%s", v >= 0.5f ? "On" : "Off"); break;
    case P_SNARE: std::snprintf(b, n, "%s", v >= 0.5f ? "Yours" : "Synth"); break;
    case P_LENGTH: std::snprintf(b, n, "%s", lens[std::lround(v * 3)]); break;
    case P_SPACE: case P_VOLUME: {
        const double db = todb(levelKnob(v));
        if (db < -60) std::snprintf(b, n, "-inf"); else std::snprintf(b, n, "%+.1f", std::fabs(db) < 0.05 ? 0.0 : db);
        break;
    }
    default: std::snprintf(b, n, "%.0f", v * 100.0); break;
    }
}
void CraterCore::prepare(double fs, int maxBlock) { fs_ = fs; engine_.prepare(fs, maxBlock); }
void CraterCore::process(const float* const*, float* const* out, int n) {
    ScopedFlushDenormals ftz;
    engine_.process(out, n);
}
gui::Editor* CraterCore::createEditor() { return createCraterEditor(this); }
void CraterCore::editorSize(int& w, int& h) const { craterEditorSize(w, h); }
bool CraterCore::dropSnare(const char* path) {
    const bool file = path && *path;
    if (file && !engine_.useSnareFile(path)) return false;
    if (!file) engine_.setSnarePath("");
    guiBegin(P_SNARE); guiSet(P_SNARE, file ? 1.f : 0.f); guiEnd(P_SNARE);
    return true;
}

} // namespace crater

const PluginDescriptor& pluginDescriptor() {
    static const PluginDescriptor d = {
        "Crater", PLUGIN_VENDOR, PLUGIN_URL, "1.0.0", 1000,
        ('L' << 24) | ('v' << 16) | ('C' << 8) | 'r',
        {0x16FAB2B7, 0xB7094346, 0x8B652D9B, 0x4D2E8B19},
        "Instrument|Drum",
        true,
    };
    return d;
}
PluginCore* createPluginCore() { return new crater::CraterCore(); }
