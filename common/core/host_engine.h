#pragma once
// Format-neutral host plumbing shared by the VST2 and VST3 wrappers (header-only, included by them only):
//   MidiQueue     pre-allocated event queue; never allocates, never loses a note-off
//   ParamLane     parameter changes inside one block (VST3 queues) and where to split the block for them
//   HostRenderer  runs the core block by block: missing/aliased/NaN buffers, sub-blocks, MIDI offsets,
//                 transport position, output guard and the click-free latency-compensated bypass
//   valueFromText typed text -> normalized value, using the parameter's own display mapping
// Everything called from process() is allocation- and lock-free after prepare().
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "plugin_core.h"

#if defined(__GNUC__) && !defined(_WIN32)
#pragma GCC visibility push(hidden)
#endif

namespace hosting {

inline bool finiteBits(float v) { uint32_t b; std::memcpy(&b, &v, 4); return (b & 0x7F800000u) != 0x7F800000u; }

// ---------------------------------------------------------------- MIDI
class MidiQueue {
public:
    static constexpr int kCapacity = 16384;  // events per process() call
    static constexpr int kOpenMax = 6144;    // beyond this only events that end a note are taken, so every
                                             // accepted note-on finds room for its note-off

    MidiQueue() { ev_.reserve(kCapacity + kFlushMax); sorted_.resize(kCapacity + kFlushMax); keys_.resize(kCapacity + kFlushMax); clear(); }

    void clear() {
        ev_.clear();
        std::memset(lostOff_, 0, sizeof lostOff_);
        anyLost_ = false;
    }
    bool empty() const { return ev_.empty() && !anyLost_; }
    int size() const { return (int)ev_.size(); }
    MidiEvent* data() { return ev_.data(); }

    // note-on with velocity 0 becomes a note-off; negative offsets become 0
    void push(MidiEvent m) {
        if (m.offset < 0) m.offset = 0;
        m.data1 &= 0x7F;
        m.data2 &= 0x7F;
        if (m.type() == 0x90 && m.data2 == 0) m.status = (uint8_t)(0x80 | m.channel());
        const int n = (int)ev_.size();
        if (n < kOpenMax || (n < kCapacity && endsNote(m))) { ev_.push_back(m); return; }
        // completely full: remember one note-off per key and deliver it at the end of the block instead
        if (m.type() == 0x80) { lostOff_[m.channel()][m.data1 >> 5] |= 1u << (m.data1 & 31); anyLost_ = true; }
    }

    // Before rendering n samples: clamp offsets into the block, add lost note-offs, sort by offset
    // (events with equal offsets keep their order). No allocation (std::stable_sort would allocate).
    void finish(int n) {
        const int last = n > 0 ? n - 1 : 0;
        for (MidiEvent& m : ev_) if (m.offset > last) m.offset = last;
        if (anyLost_) {
            for (int ch = 0; ch < 16; ++ch)
                for (int k = 0; k < 128; ++k)
                    if (lostOff_[ch][k >> 5] >> (k & 31) & 1)
                        ev_.push_back(MidiEvent{last, (uint8_t)(0x80 | ch), (uint8_t)k, 0, 0});
            std::memset(lostOff_, 0, sizeof lostOff_);
            anyLost_ = false;
        }
        const size_t cnt = ev_.size();
        bool ok = true;
        for (size_t i = 1; i < cnt && ok; ++i) ok = ev_[i - 1].offset <= ev_[i].offset;
        if (ok) return;
        for (size_t i = 0; i < cnt; ++i) keys_[i] = (uint64_t)(uint32_t)ev_[i].offset << 32 | (uint64_t)i;
        std::sort(keys_.begin(), keys_.begin() + (std::ptrdiff_t)cnt);
        for (size_t i = 0; i < cnt; ++i) sorted_[i] = ev_[(size_t)(keys_[i] & 0xFFFFFFFFu)];
        std::memcpy(ev_.data(), sorted_.data(), cnt * sizeof(MidiEvent));
    }

    // Keep everything for the next block that renders audio (parameter flush calls have 0 samples).
    void holdForNextBlock() { for (MidiEvent& m : ev_) m.offset = 0; }

private:
    static constexpr int kFlushMax = 16 * 128;
    static bool endsNote(const MidiEvent& m) {
        if (m.type() == 0x80) return true;
        return m.type() == 0xB0 && ((m.data1 == 64 && m.data2 < 64) || m.data1 == 120 || m.data1 == 123);
    }
    std::vector<MidiEvent> ev_, sorted_;
    std::vector<uint64_t> keys_;
    uint32_t lostOff_[16][4];
    bool anyLost_ = false;
};

// ---------------------------------------------------------------- parameter changes inside a block
// Continuous parameters follow the straight lines between the host's points in steps of kRampStep samples;
// stepped parameters (and bypass) switch at their point. A block whose changes all sit at sample 0 (what
// most hosts send) is rendered in one piece.
struct ParamSink {
    virtual ~ParamSink() {}
    virtual void setLaneValue(int id, float v) = 0;
};

class ParamLanes {
public:
    static constexpr int kRampStep = 64, kMinStep = 32;

    void prepare(int maxLanes) {
        lanes_.reserve((size_t)maxLanes);
        pts_.reserve(16384);
    }
    void clear() { lanes_.clear(); pts_.clear(); }
    bool empty() const { return lanes_.empty(); }

    // begin one parameter; false = no room (caller applies the last value at once)
    bool begin(int id, bool stepped, float current, int numPoints) {
        if (lanes_.size() >= lanes_.capacity() || pts_.size() + (size_t)std::max(0, numPoints) > pts_.capacity()) return false;
        lanes_.push_back(Lane{id, stepped, (int)pts_.size(), 0, 0, -1, current});
        return true;
    }
    void point(int offset, float v) {
        if (pts_.size() >= pts_.capacity() || lanes_.empty()) return;
        Lane& l = lanes_.back();
        if (l.count) offset = std::max(offset, pts_.back().offset); // must be ordered; repair if not
        pts_.push_back(Point{std::max(0, offset), v});
        ++l.count;
    }
    void end() { if (!lanes_.empty() && !lanes_.back().count) lanes_.pop_back(); }

    // Applies the values for the sub-block starting at sample a of n and returns where that sub-block ends.
    int advance(int a, int n, ParamSink& sink) {
        int b = n;
        for (const Lane& l : lanes_) {
            for (int k = l.next; k < l.count; ++k) { // first point that lies ahead
                const int o = std::min(at(l, k).offset, n - 1);
                if (l.stepped) {
                    if (o >= a + kMinStep) { b = std::min(b, o); break; }
                } else if (o > a) {
                    b = std::min(b, a + kRampStep);
                    break;
                }
            }
        }
        if (n - b < kMinStep / 2) b = n; // no tiny leftovers
        const int t = b - 1;
        for (Lane& l : lanes_) {
            if (l.next >= l.count) continue;
            const int before = l.next;
            while (l.next < l.count && std::min(at(l, l.next).offset, n - 1) <= t) {
                l.prevV = at(l, l.next).v;
                l.prevO = std::min(at(l, l.next).offset, n - 1);
                ++l.next;
            }
            float v = l.prevV;
            if (!l.stepped && l.next < l.count) {
                const Point& p = at(l, l.next);
                const int o1 = std::min(p.offset, n - 1);
                if (o1 > l.prevO) v += (p.v - l.prevV) * (float)(t - l.prevO) / (float)(o1 - l.prevO);
            } else if (l.next == before) {
                continue; // stepped, its point is still ahead
            }
            sink.setLaneValue(l.id, v);
        }
        return b;
    }

private:
    struct Point { int offset; float v; };
    struct Lane { int id; bool stepped; int first, count, next, prevO; float prevV; };
    const Point& at(const Lane& l, int k) const { return pts_[(size_t)(l.first + k)]; }
    std::vector<Lane> lanes_;
    std::vector<Point> pts_;
};

// ---------------------------------------------------------------- renderer
class HostRenderer {
public:
    void init(PluginCore* core, bool instrument) { core_ = core; instrument_ = instrument; }
    bool prepared() const { return prepared_; }
    double sampleRate() const { return fs_; }
    int maxBlock() const { return maxBlock_; }

    static double saneRate(double fs) { return fs > 0.0 && fs < 1e8 ? fs : 44100.0; } // also catches NaN

    // host thread, normally not while audio runs (the exclusive scope copes if it does). prepare() and reset() return
    // false and change nothing if the host calls from inside our own process()
    bool prepare(double fs, int maxBlock) {
        PluginCore::ExclusiveScope ex(core_);
        if (!ex) return false;
        fs_ = saneRate(fs);
        maxBlock_ = std::min(1 << 20, maxBlock > 0 ? maxBlock : 4096);
        core_->prepare(fs_, maxBlock_);
        for (auto& b : in_) b.assign((size_t)maxBlock_, 0.f);
        trash_.assign((size_t)maxBlock_, 0.f);
        latency_ = std::max(0, core_->latencySamples());
        ringLen_ = latency_ > 0 ? latency_ + maxBlock_ : 0;
        for (auto& r : ring_) r.assign((size_t)ringLen_, 0.f);
        fadeStep_ = (float)(1.0 / std::max(1.0, kFadeSeconds * fs_));
        prepared_ = true;
        clearBypass();
        return true;
    }
    bool reset(MidiQueue* midi = nullptr) {
        PluginCore::ExclusiveScope ex(core_);
        if (!ex) return false;
        core_->reset();
        if (midi) midi->clear(); // events from before the pause must not sound after it
        clearBypass();
        return true;
    }

    void setBypass(bool on) { bypass_.store(on, std::memory_order_relaxed); core_->setHostBypassed(on); }
    bool bypass() const { return bypass_.load(std::memory_order_relaxed); }

    // tail the host has to keep feeding after the input stops: the core's own tail plus the lookahead
    int tail() const {
        const int64_t t = (int64_t)std::max(0, core_->tailSamples()) + std::max(0, core_->latencySamples());
        return (int)std::min<int64_t>(t, 0x7FFFFFFF);
    }

    // One host block. entered = what core->audioEnter() returned; the caller holds the gate around everything
    // it does with the MIDI queue and this call, and calls audioLeave() afterwards.
    // in/out channels may be null, equal, swapped or overlapping. midi/lanes/sink may be null.
    void render(const float* inL, const float* inR, float* outL, float* outR, int n, const Transport& t0,
                MidiQueue* midi, ParamLanes* lanes, ParamSink* sink, bool entered) {
        if (n <= 0) return;
        if (!entered || !prepared_) { // being reconfigured right now, or never set up
            if (lanes && sink) for (int a = 0; a < n;) a = lanes->advance(a, n, *sink);
            if (outL) std::memset(outL, 0, sizeof(float) * (size_t)n);
            if (outR) std::memset(outR, 0, sizeof(float) * (size_t)n);
            if (midi && entered) midi->holdForNextBlock();
            return;
        }
        // The core reads a private copy of each chunk, so in-place, swapped (inL == outR) and shared
        // (inL == inR) host buffers are all safe.
        if (outR == outL) outR = nullptr;
        if (midi) midi->finish(n);
        int ev = 0;
        const int evCount = midi ? midi->size() : 0;
        for (int a = 0; a < n;) {
            const int segEnd = lanes && sink && !lanes->empty() ? lanes->advance(a, n, *sink) : n;
            while (a < segEnd) {
                const int len = std::min(segEnd - a, maxBlock_);
                if (instrument_) {
                    std::memset(in_[0].data(), 0, sizeof(float) * (size_t)len);
                    std::memset(in_[1].data(), 0, sizeof(float) * (size_t)len);
                } else {
                    copyIn(in_[0].data(), inL ? inL + a : nullptr, len);
                    copyIn(in_[1].data(), inR ? inR + a : nullptr, len);
                }
                int evEnd = ev;
                if (midi) {
                    MidiEvent* e = midi->data();
                    while (evEnd < evCount && e[evEnd].offset < a + len) { e[evEnd].offset -= a; ++evEnd; }
                    core_->setMidi(evEnd > ev ? e + ev : nullptr, evEnd - ev);
                    ev = evEnd;
                }
                Transport t = t0;
                if (t.playing && a > 0) {
                    t.ppq += (double)a / fs_ * t.bpm / 60.0;
                    // the bar moves along; the loop does not, because some hosts report one and play straight through it
                    const double bar = 4.0 * t.tsNum / t.tsDen;
                    if (t.barValid && bar > 0) t.barPpq += std::floor((t.ppq - t.barPpq) / bar + 1e-9) * bar;
                }
                core_->setTransport(t);
                const float* ip[2] = {in_[0].data(), in_[1].data()};
                float* op[2] = {outL ? outL + a : trash_.data(), outR ? outR + a : trash_.data()};
                if (op[0] == op[1]) op[1] = in_[1].data(); // both missing: any distinct scratch will do
                core_->process(ip, op, len);
                guard(op[0], op[1], len);
                if (!instrument_) bypassMix(op[0], op[1], len);
                a += len;
            }
        }
        core_->setMidi(nullptr, 0);
        if (midi) midi->clear();
    }

private:
    static constexpr double kFadeSeconds = 0.012;
    static constexpr uint32_t kMaxInBits = 0x42C80000u; // 100.0f

    static void copyIn(float* d, const float* s, int n) {
        if (!s) { std::memset(d, 0, sizeof(float) * (size_t)n); return; }
        std::memcpy(d, s, sizeof(float) * (size_t)n);
        // NaN, Inf or absurd levels from a broken plugin in front of us must not poison filters and delay
        // lines (they would ring for many seconds). +-100 is +40 dBFS: no real signal gets there.
        uint32_t bad = 0;
        for (int i = 0; i < n; ++i) { uint32_t b; std::memcpy(&b, d + i, 4); bad |= (uint32_t)((b & 0x7FFFFFFFu) > kMaxInBits); }
        if (bad) for (int i = 0; i < n; ++i) d[i] = finiteBits(d[i]) ? std::min(100.f, std::max(-100.f, d[i])) : 0.f;
    }

    // last line of defence behind the plugins' own guards: silence and a clean restart instead of NaN
    void guard(float* l, float* r, int n) {
        uint32_t bad = 0;
        for (int i = 0; i < n; ++i) {
            uint32_t a, b;
            std::memcpy(&a, l + i, 4);
            std::memcpy(&b, r + i, 4);
            bad |= (uint32_t)((a & 0x7F800000u) == 0x7F800000u) | (uint32_t)((b & 0x7F800000u) == 0x7F800000u);
        }
        if (!bad) return;
        std::memset(l, 0, sizeof(float) * (size_t)n);
        std::memset(r, 0, sizeof(float) * (size_t)n);
        core_->reset();
    }

    void clearBypass() {
        for (auto& r : ring_) std::fill(r.begin(), r.end(), 0.f);
        ringPos_ = 0;
        fade_ = bypass() ? 1.f : 0.f; // no fade when a project opens with the plugin bypassed
    }

    // dry = in_[] of this chunk. The core keeps running while bypassed, so tails, meters and lookahead
    // are up to date and switching back is seamless.
    void bypassMix(float* l, float* r, int n) {
        const float target = bypass() ? 1.f : 0.f;
        float* out[2] = {l, r};
        int rd = 0;
        if (ringLen_ > 0) {
            rd = ringPos_ - latency_;
            if (rd < 0) rd += ringLen_;
            for (int c = 0; c < 2; ++c) {
                const int first = std::min(n, ringLen_ - ringPos_);
                std::memcpy(ring_[c].data() + ringPos_, in_[c].data(), sizeof(float) * (size_t)first);
                if (n > first) std::memcpy(ring_[c].data(), in_[c].data() + first, sizeof(float) * (size_t)(n - first));
            }
            ringPos_ = (ringPos_ + n) % ringLen_;
        }
        if (fade_ == 0.f && target == 0.f) return;
        const float f0 = fade_;
        for (int c = 0; c < 2; ++c) {
            float f = f0;
            const float* ring = ringLen_ > 0 ? ring_[c].data() : nullptr;
            int p = rd;
            for (int i = 0; i < n; ++i) {
                float dry;
                if (ring) { dry = ring[p]; if (++p == ringLen_) p = 0; }
                else dry = in_[c][(size_t)i];
                f = target > f ? std::min(target, f + fadeStep_) : std::max(target, f - fadeStep_);
                if (f >= 1.f) out[c][i] = dry;                 // bit-exact while bypassed
                else if (f > 0.f) out[c][i] += (dry - out[c][i]) * (f * f * (3.f - 2.f * f));
            }
            fade_ = f;
        }
    }

    PluginCore* core_ = nullptr;
    bool instrument_ = false, prepared_ = false;
    double fs_ = 44100.0;
    int maxBlock_ = 4096;
    std::vector<float> in_[2], trash_;
    std::atomic<bool> bypass_{false};
    std::vector<float> ring_[2];
    int ringLen_ = 0, ringPos_ = 0, latency_ = 0;
    float fade_ = 0.f, fadeStep_ = 1.f;
};

// ---------------------------------------------------------------- text -> value
inline bool startsNumeric(const char* t) { return t[0] && (std::isdigit((unsigned char)t[0]) || t[0] == '-' || t[0] == '+' || t[0] == '.'); }

inline bool sameText(const char* a, const char* b) {
    while (*a == ' ') ++a;
    while (*b == ' ') ++b;
    for (; *a && *b; ++a, ++b)
        if (std::tolower((unsigned char)*a) != std::tolower((unsigned char)*b)) return false;
    while (*a == ' ') ++a;
    while (*b == ' ') ++b;
    return *a == 0 && *b == 0;
}

// number at the start of a value text in its base unit, so "1.2 kHz", "1.2k" and "1200" agree and
// "0.50 s" is not taken for half a millisecond. Returns false if the text is not a number.
inline bool parseNumber(const char* t, double& v) {
    char* e = nullptr;
    while (*t == ' ') ++t;
    if (!startsNumeric(t)) return false; // keeps "inf"/"nan"/hex-like words out
    v = std::strtod(t, &e);
    if (e == t || !std::isfinite(v)) return false;
    while (*e == ' ') ++e;
    if ((*e == 'k' || *e == 'K')) v *= 1000.0;
    else if ((*e == 's' || *e == 'S') && (e[1] == 0 || e[1] == ' ' || e[1] == 'e')) v *= 1000.0; // seconds -> ms
    return true;
}

// Search the parameter's own display mapping: exact text first ("Auto", "Off"), else the value whose shown
// number is closest. A shown text covers a small range of values: the centre of that range is returned,
// except that the text of the current value returns exactly the current value.
inline bool valueFromText(const PluginCore& core, int id, const char* text, double& out) {
    char f[64];
    const float cur = core.param(id);
    core.hostText(id, cur, f, sizeof f);
    if (sameText(f, text)) { out = cur; return true; }
    if (char* sp = startsNumeric(f) ? std::strrchr(f, ' ') : nullptr) { // the shown number typed without its unit
        *sp = 0;
        if (sameText(f, text)) { out = cur; return true; }
    }
    double d = 0;
    const bool numeric = parseNumber(text, d);
    const int steps = core.info(id).stepCount;
    const int N = steps > 0 ? steps : 2000;
    int exLo = -1, exHi = -1, nLo = -1, nHi = -1;
    double bestErr = 1e300;
    for (int k = 0; k <= N; ++k) {
        core.hostText(id, (float)((double)k / N), f, sizeof f);
        if (sameText(f, text)) {
            if (exLo < 0) exLo = k;
            if (exHi < 0 || exHi == k - 1) exHi = k;
            continue;
        }
        double fd;
        if (!numeric || exLo >= 0 || !parseNumber(f, fd)) continue;
        const double err = std::fabs(fd - d);
        if (err < bestErr - 1e-12) { bestErr = err; nLo = nHi = k; }
        else if (err <= bestErr + 1e-12 && nHi == k - 1) nHi = k;
    }
    if (exLo >= 0) { out = 0.5 * (exLo + exHi) / N; return true; }
    if (nLo < 0) return false;
    out = 0.5 * (nLo + nHi) / N;
    return true;
}

} // namespace hosting

#if defined(__GNUC__) && !defined(_WIN32)
#pragma GCC visibility pop
#endif
