#pragma once
// CRATER playback engine: voices, choke, velocity, bar-line landing, and the hand-over of finished renders from the
// pool (crater_render.h) to the audio thread. The audio thread never allocates, frees, locks or waits, except in an
// offline export, where a missing render is made on the spot. A host that runs more than a second ahead of real time
// without saying so counts as an export too (ExportGuess): it has that second to spare.
//
// Buffer hand-over: a worker puts a new Handle into Slot::pending (atomic exchange). The audio thread takes it at the
// start of the next block, plays it from the next note on, and pushes the old one onto a lock-free list once no voice
// uses it; a worker deletes it there. A playing buffer is therefore never freed and never swapped under a voice.
// Renders made for an export stay in Slot::onSpot and go when it ends, so live playback finds its own buffers again.
#include <array>

#include "core/plugin_core.h"
#include "crater_render.h"

namespace crater {

enum Param { P_SIZE, P_DARK, P_DIRT, P_TAIL, P_KEY, P_PUMP, P_GATE, P_SUB, P_SNARE, P_SPACE, P_VOLUME, P_LENGTH, kNumParams };

// ================================================================== interpolating reader (48 kHz buffers -> host rate)
class Resampler {
public:
    static constexpr int kTaps = 32, kPhases = 256;
    void prepare(double hostRate);
    // sample at `pos` of a buffer whose index 0 is src[0]; reads src[floor(pos) - 15 .. floor(pos) + 16]
    inline void at(const float* l, const float* r, double pos, float& ol, float& or_) const;
private:
    std::vector<float> tab_;
};

// ================================================================== swell shape
// Plays a forward tail backwards so that it ends on the bar line, for ANY length up to the rendered tail: one smooth
// level curve (startDb * (1 - u)^exp minus a 3-number fit of the tail's own decay) and a mono -> wide side gain, both
// evaluated on a 64-frame grid while it plays. Round 3's swellOnly() / fixedRise() / swellWidth(), without a re-render.
class SwellShape {
public:
    void start(const Rendered& r, double frames);         // frames: length of the swell at 48 kHz
    double length() const { return len_; }
    // level and side gain at p frames before the land. p must not grow between calls (time runs forward)
    inline void at(double p, float& level, float& side);
private:
    const Rendered* r_ = nullptr;
    double len_ = 1, q1_ = 0, q2_ = 0, gain_ = 1, fadeIn_ = 1;
    ptrdiff_t node_ = 0;
    float lv_[2] = {0, 0}, sd_[2] = {0, 0}, y_ = -1;
    float level(double p) const;
    void next();
};
St playSwell(const Rendered& r, const SoundDef& d, double seconds);   // offline helper (tools, tests)

// ================================================================== is this an export nobody announced?
// Fed once per block with the clock on the wall. On: the host got more than a second ahead. The lead leaks away over 5 s,
// so an audio clock that is a little fast never adds up. Off: the host waits between blocks again (0.2 s of audio), or is
// no longer faster than real time (over 0.6 s).
class ExportGuess {
public:
    static constexpr double kLead = 1.0;
    void reset() { *this = ExportGuess(); }
    // start: now; idle: since the last block was finished; audio: length of this block (all in seconds)
    bool step(double start, double idle, double audio);
private:
    bool on_ = false;
    double at_ = -1, prev_ = 0, lead_ = 0;
    double a_ = 0, idle_ = 0, a2_ = 0, wall2_ = 0;                     // the two windows
};

// ================================================================== engine
enum class SnareStatus { Synth, Loading, Yours, Missing };
enum class SoundStatus { OnDemand, Rendering, Ready };                 // OnDemand: a riser nobody has played yet

class Engine : private RenderClient {
public:
    static constexpr int kVoices = 24, kGhosts = 12;                   // ghosts: stolen and re-synced voices during their short fade
    explicit Engine(const PluginCore& core);
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    void prepare(double sampleRate, int maxBlock);
    void reset();
    void process(float* const* out, int n);

    // ---- any non-audio thread
    void audition(int note, int velocity);                             // lock-free, one GUI thread
    bool setSnarePath(const std::string& utf8);                        // "" = none. Loads in the background
    bool useSnareFile(const std::string& utf8);                        // loads it now; false: unreadable, and nothing has changed
    std::string snarePath() const;
    SnareStatus snareStatus() const { return snareStatus_.load(std::memory_order_relaxed); }
    SoundStatus status(int sound) const;
    int rendersPending() const { return missing_.load(std::memory_order_relaxed); }
    std::vector<uint8_t> extraState() const;
    void setExtraState(const void* data, size_t size);
    static int handlesAlive() { return alive_.load(std::memory_order_relaxed); }     // for the tests: 0 when no instance is left
    size_t memoryBytes() const { return held_.load(std::memory_order_relaxed); }      // renders this instance holds
    bool waitReady(double seconds);                                    // tests and tools: until nothing is missing

    // ---- for the GUI (atomics written by the audio thread)
    std::array<std::atomic<uint32_t>, kMaxSounds> hits{};              // (count << 8) | velocity of the last note
    std::atomic<int> lastSound{-1};
    // per sound: 0 = no swell or riser on its way, else (bar it lands on, 0 = unknown) << 12 | 1..4001 = how far it has come
    std::array<std::atomic<uint32_t>, kMaxSounds> landing{};
    std::atomic<float> outPeak{0.f};                                   // loudest output sample; the GUI takes it with exchange(0)

private:
    struct Handle {
        std::shared_ptr<const Rendered> r; RenderKey key; int refs = 0; Handle* next = nullptr;
        Handle() { alive_.fetch_add(1, std::memory_order_relaxed); }
        ~Handle() { alive_.fetch_sub(1, std::memory_order_relaxed); }
    };
    inline static std::atomic<int> alive_{0};
    struct Slot {
        std::atomic<Handle*> pending{nullptr};
        Handle* active = nullptr;                                      // audio thread
        Handle* onSpot = nullptr;                                      // audio thread: made for an export, dropped when it ends
        RenderKey want, have;                                          // pool lock
    };
    struct Voice {
        bool on = false, waiting = false, freeRun = false, gated = false;
        int snd = 0, vel = 0;
        uint32_t order = 0;
        Handle* h[2] = {nullptr, nullptr};                             // hard, soft layer
        float lw[2] = {1, 0}, gain = 1, wetGain = 1;
        float softMix = 0;                                             // a repeated bomb: at least this much of the soft take
        double pos = 0, step = 1;                                      // hits, risers: frame of the next output sample
        double left = 0;                                               // risers, swells: frames until the land
        int64_t rem = 0;                                               // the same in output samples
        int64_t remAtStart = 0; int bar = 0;                           // for the GUI: rem at the note, the bar it lands on
        double target = 0;                                             // land position (quarter notes)
        int64_t t = 0;                                                 // output samples played (waiting: waited)
        int fadeIn = 0, fadeInLen = 0, rel = -1, relLen = 1;
        double tailAt = -1, tailLen = 1;                               // TAIL / GATE, output samples
        float tilt = 0, tiltEnd = 0, z[4] = {0, 0, 0, 0};              // high-shelf gain - 1 (tiltEnd: reached at a riser's land)
        SwellShape swell;
        float level = 0;                                               // last chunk's peak: which voice to steal
    };

    // ---- RenderClient (workers, pool lock held)
    void poll(double now) override;
    bool nextWant(const std::function<bool(const RenderKey&)>& busy, Want& w) override;
    bool wants(const RenderKey& k) const override;
    void deliver(const RenderKey& k, const std::shared_ptr<const Rendered>& r) override;
    bool nextLoad(std::string& path) override;
    void loaded(const std::string& path, std::shared_ptr<const SnareFile> f) override;
    void updateWants();
    void freeDead();

    void setup(double sampleRate);
    void waitPlayable();                                               // at most a second: until the first notes have something to play

    // ---- audio thread
    Snapshot liveSnapshot() const;
    void installPending();
    void retire(Handle* h);
    void ref(Voice& v, int layer, Handle* h);
    void freeVoice(Voice& v);
    Handle* fetch(int snd, bool soft);                                 // realtime: what is there; offline: the exact render
    void noteOn(int snd, int vel, int offset);
    bool attachBuffers(Voice& v);
    Voice* newVoice();
    void release(Voice& v, double sec);
    void toGhost(Voice& v, double sec);
    void syncTransport(int n);
    void render(int n);                                                // all voices into mix_
    void renderVoice(Voice& v, int n, float* dl, float* dr, float* wl, float* wr);
    void publish(float* const* out, int n);                            // landing[], outPeak
    void readPart(const Pcm& p, double pos, double step, int n, float g, float* l, float* r, bool backwards);

    const PluginCore& core_;
    RenderPool* pool_;
    Slot slots_[kMaxSounds][2];
    std::atomic<Handle*> dead_{nullptr};
    Voice voices_[kVoices + kGhosts];
    Resampler rs_;
    double fs_ = 48000, base_ = 1, bpm_ = 120, spb_ = 24000, bpb_ = 4, barStart_ = 0, blockPpq_ = 0, nextPpq_ = 0, topPpq_ = -1e300, still_ = 0;
    bool running_ = false, offline_ = false;
    uint32_t order_ = 0;
    double lastOn_[kMaxSounds];                                        // engine time (s) of each sound's last note
    double clock_ = 0;
    ExportGuess guess_;
    double blockEnd_ = 0;                                              // wall clock (s)
    bool announced_ = false;                                           // this host tells us about its exports: no guessing
    float space_ = 1, volume_ = 1;
    static constexpr int kChunk = 128;
    std::vector<float> scratch_;                                       // decode + mix buffers
    float *decL_ = nullptr, *decR_ = nullptr, *mix_[4] = {}, *tmp_[4] = {}, *env_ = nullptr;

    // audio thread -> workers
    std::atomic<uint64_t> used_{0}, request_{0};
    std::atomic<size_t> held_{0};
    std::atomic<int> milliBpm_{120000}, milliBpb_{4000}, lastSection_{-1};
    std::atomic<bool> commitNow_{true}, played_{false};                // played_: process() has run since prepare()
    // GUI -> audio
    std::array<std::atomic<uint16_t>, 16> audQ_{};
    std::atomic<uint32_t> audW_{0}, audR_{0};
    // pool lock
    Snapshot seen_, snap_;
    bool haveSnap_ = false;
    double changedAt_ = 0, firstChange_ = 0;
    double tempoAt_ = 0, tempoMoved_ = 0, tempoSet_ = -1e9;            // last change of the tempo, last real one (0.1 BPM), last commit
    int tempoRef_ = 120000;
    std::string snarePath_;
    bool loadWanted_ = false, loading_ = false;
    std::shared_ptr<const SnareFile> snare_;
    uint64_t snareHash_ = 0;                                           // from the state: what the file was when the set was saved
    // status
    std::atomic<SnareStatus> snareStatus_{SnareStatus::Synth};
    std::atomic<int> missing_{0};
    std::atomic<uint64_t> readyMask_{0};
};

// ------------------------------------------------------------------ musical time (also used by the tests)
constexpr double kLateHitSec = 0.030; // a hit whose render isn't there yet may start this much late
constexpr double kOnBarSec = 0.030;   // a note this close to a bar line counts as on it
// The bar line a swell lands on: the next one after the note
double swellTarget(double notePpq, double bpm, double bpb, double barStart);
// The bar line a riser lands on: `bars` bars after the start of the bar the note is in
double riserTarget(double notePpq, double bpm, double bpb, double barStart, int bars);
double velGain(int velocity);         // -20 dB at 1 .. 0 dB at 127
double levelKnob(double v);           // SPACE, VOLUME: 0 -> 0, 0.7071 -> 1 (0 dB), 1 -> 2 (+6 dB)
double tailBeats(int step, double bpb);   // TAIL step -> beats, 0 = DESIGN

} // namespace crater
