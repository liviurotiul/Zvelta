#pragma once
// CRATER background rendering: compact buffers, one process-wide store that shares identical renders between plugin
// instances, and a render pool of 2 low-priority threads.
//
// Threads: everything here belongs to the workers and the host's non-audio threads. The audio thread touches only
// Pcm::decode and the atomics of the engine (crater_engine.h); the exception is offline export, where RenderPool::
// renderNow blocks on purpose so that no hit is ever missing.
#include <condition_variable>
#include <functional>
#include <list>
#include <mutex>
#include <thread>
#include <unordered_map>

#include "crater_recipes.h"

namespace crater {

// ================================================================== compact audio buffer
// Block floating point: 16-bit samples with one float scale per 64 frames (noise about -96 dB under each block's own
// peak, also at the end of a long tail). Stored mono when both channels are equal.
class Pcm {
public:
    static constexpr size_t kBlock = 64;
    void encode(const St& s, float gain = 1.f);
    size_t frames() const { return frames_; }
    size_t bytes() const { return data_.capacity() * 2 + scale_.capacity() * 4; }
    // frames [a, a + n) into l / r (a may be negative or past the end: silence there). r may be null for a mono read
    void decode(ptrdiff_t a, size_t n, float* l, float* r) const;
    St toSt() const;
private:
    size_t frames_ = 0;
    bool stereo_ = false;
    std::vector<int16_t> data_;     // blocks of 64 L, then 64 R when stereo
    std::vector<float> scale_;
};

// ================================================================== a finished render
struct Rendered {
    Pcm dry, wet;                   // level included (velocity 127, SPACE and VOLUME at 0 dB)
    size_t frames = 0;              // longest part
    size_t land = 0, stop = 0;      // risers
    double gainDb = 0;              // the one static gain that was applied (information)
    double renderMs = 0;
    // Swells: control-rate analysis of the forward tail, so the audio thread can fit it to any length
    static constexpr size_t kHop = 64;
    struct Swell {
        double startDb = -36, exp = 1.15, boostDb = 6;
        std::vector<float> frameDb;       // 50 ms frames every 10 ms, dB
        std::vector<float> ratio;         // per hop: mid / side level (200 ms) - what the width curve needs
        std::vector<float> kMid, kSide;   // per hop: K-weighted power of mid / side, first 120 ms
        float peak = 0;                   // largest sample in the first 100 ms
    } swell;
    size_t bytes() const { return sizeof *this + dry.bytes() + wet.bytes() + 4 * (swell.frameDb.size() + swell.ratio.size() + swell.kMid.size() * 2); }
};

// ================================================================== what identifies a render
struct Snapshot {                   // the macros a render reads, quantised
    int size = 50, dark = 50, dirt = 50, pump = 50, key = 2, sub = 1, bars = 4;
    int milliBpm = 120000, milliBpb = 4000;
    uint64_t snare = 0;             // content hash of the user's snare, 0 = SYNTH
    bool operator==(const Snapshot& o) const { return size == o.size && dark == o.dark && dirt == o.dirt && pump == o.pump && key == o.key && sub == o.sub && bars == o.bars && milliBpm == o.milliBpm && milliBpb == o.milliBpb && snare == o.snare; }
    bool operator!=(const Snapshot& o) const { return !(*this == o); }
};
struct RenderKey {
    uint64_t snare = 0;
    int32_t milliBpm = 0;
    int16_t milliBpb = 0;
    uint8_t sound = 255, soft = 0, size = 0, dark = 0, dirt = 0, pump = 0, key = 0, sub = 0, bars = 0, pad = 0;
    bool valid() const { return sound != 255; }
    bool operator==(const RenderKey& o) const { return std::memcmp(this, &o, sizeof *this) == 0; }
    bool operator!=(const RenderKey& o) const { return !(*this == o); }
};
static_assert(sizeof(RenderKey) == 24, "RenderKey has padding: memcmp would read garbage");
// Only the fields the sound depends on are set, so a DIRT change leaves the key of a sound without D_DIRT alone
RenderKey makeKey(int sound, bool soft, const Snapshot& s);
Macros keyMacros(const RenderKey& k);

// ------------------------------------------------------------------ snare sources
struct SnareFile { St data; uint64_t hash = 0; };
// The user's WAV: 48 kHz, trimmed to 1 ms before the hit, faded after 1.5 s, peak 1. nullptr if it can't be read.
std::shared_ptr<const SnareFile> loadSnareFile(const std::string& utf8Path);
std::shared_ptr<const St> synthSource(int key, bool soft = false);   // the SYNTH snare on the KEY root or fifth (drumSnare(), cached)

// Runs the recipe and its level stage. Throws Cancelled. No locks, no globals except the IR and SYNTH caches.
std::shared_ptr<const Rendered> renderSound(const RenderKey& k, const SnareFile* snare, const Cancel& cancel = {});
// The same render before it is packed (author tools and tests)
void renderRaw(const RenderKey& k, const SnareFile* snare, const Cancel& cancel, RenderOut& out, double* gainDb = nullptr);

constexpr double kCeilDb = -1.2;    // true-peak ceiling at velocity 127

// ================================================================== pool
class RenderClient {                // one plugin instance; every call comes with the pool's lock held
public:
    virtual ~RenderClient() {}
    struct Want { RenderKey key; float priority = 1e9f; std::shared_ptr<const SnareFile> snare; };
    virtual void poll(double nowMs) = 0;                                                  // read the parameters, update the wishes
    virtual bool nextWant(const std::function<bool(const RenderKey&)>& busy, Want& w) = 0; // most urgent missing render
    virtual bool wants(const RenderKey& k) const = 0;
    virtual void deliver(const RenderKey& k, const std::shared_ptr<const Rendered>& r) = 0;
    virtual bool nextLoad(std::string& path) = 0;                                          // a snare file to read
    virtual void loaded(const std::string& path, std::shared_ptr<const SnareFile> f) = 0;
};
class RenderPool {
public:
    static RenderPool* acquire();   // starts the threads with the first instance
    static void release();          // stops and joins them with the last one
    void attach(RenderClient* c);
    void detach(RenderClient* c);   // no callback runs after this returns
    void wake() { cv_.notify_all(); }
    // Blocking: from the store, from a running worker, or rendered right here
    std::shared_ptr<const Rendered> renderNow(const RenderKey& k, const std::shared_ptr<const SnareFile>& snare);
    std::mutex& mutex() { return m_; }
    size_t storeBytes();
private:
    RenderPool();
    ~RenderPool();
    void run();
    struct Job { RenderKey key; std::atomic<bool> cancel{false}; int waiters = 0; uint64_t id = 0; };
    struct KeyHash { size_t operator()(const RenderKey& k) const { uint64_t w[3]; std::memcpy(w, &k, 24); uint64_t h = w[0]; for (int i = 1; i < 3; ++i) h = (h ^ (h >> 29) ^ w[i]) * 0x9E3779B97F4A7C15ull; return (size_t)(h ^ (h >> 32)); } };
    struct Entry { std::shared_ptr<const Rendered> r; uint64_t used = 0; };
    std::shared_ptr<const Rendered> find(const RenderKey& k);
    void insert(const RenderKey& k, const std::shared_ptr<const Rendered>& r);
    void trim(size_t maxIdle);      // drops renders no instance uses, oldest first
    uint64_t jobId_ = 0;            // a job lives on its thread's stack, so the next one may have the same address
    std::mutex m_;
    std::condition_variable cv_, done_;
    std::vector<RenderClient*> clients_;
    std::vector<Job*> jobs_;
    std::unordered_map<RenderKey, Entry, KeyHash> store_;
    std::vector<RenderKey> failed_;
    uint64_t tick_ = 0;
    double lastPoll_ = 0, idleSince_ = 0;
    bool trimmed_ = true, stop_ = false;
    std::vector<std::thread> threads_;
    void* module_ = nullptr;        // keeps this library mapped while the threads run
};
double nowMs();

} // namespace crater
