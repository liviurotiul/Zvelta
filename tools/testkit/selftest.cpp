// Tests of the test kit itself: a small effect with faults that can be switched on. Every check of checks.h must
// pass the clean effect and catch the fault it is there for (otherwise a green run means nothing).
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <thread>
#include "checks.h"
#include "core/host_engine.h"

namespace {
enum Fault { None, Click, Alloc, Alias, Dc, NoTail, Blocky, PassNan, Louder, OneSided, Rate, SwitchClick, Denormal, Stuck, Deaf, Sleepy, Short, DeafList, Slow, Asleep, kFaults };
Fault fault = None;

const ParamInfo kParams[] = {{"Gain", "dB", 0.5f, 0, "gain"}, {"Tone", "Hz", 1.0f, 0, "tone"}};
const char* const kPrograms[] = {"One", "Two"};
const float kTable[] = {0.5f, 1.0f, 0.55f, 0.5f};

const ParamInfo kToyParams[] = {kParams[0], kParams[1], {"Bright", "", 1.0f, 1, "a switch"}, {"Key", "", 0.5f, 14, "a list"}};
const float kToyTable[] = {0.5f, 1.0f, 1.0f, 0.5f, 0.55f, 0.5f, 1.0f, 0.5f};

// smoothed gain and low-pass
class Toy : public PluginCore {
public:
    Toy() : PluginCore(4, kToyParams, 2, kPrograms, kToyTable) {}
    void prepare(double fs, int) override { fs_ = fs; reset(); }
    void reset() override {
        gain_ = param(0); tone_ = param(1); bright_ = seen_ = param(2); key_ = param(3); since_ = quiet_ = 0;
        g_ = target(); a_ = 1; for (auto& c : ch_) c = {}; hold_ = 0; stuck_ = false;
    }
    void process(const float* const* in, float* const* out, int n) override {
        if (fault == Denormal) return run(in, out, n);
        ScopedFlushDenormals flush;
        run(in, out, n);
    }
private:
    void run(const float* const* in, float* const* out, int n) {
        volatile int size = 1000;
        if (fault == Alloc) { std::unique_ptr<float[]> leak(new float[(size_t)size]); leak[0] = 0; }
        bool sound = false;
        for (int i = 0; i < n; ++i) sound = sound || std::fabs(in[0][i]) > 1e-4f;
        if (param(2) != seen_) { seen_ = param(2); if (fault != Sleepy || sound) bright_ = seen_; }     // Sleepy: a switch turned in a pause is lost
        quiet_ = sound ? 0 : quiet_ + n;
        const bool take = fault == Slow ? tone_ == param(1) || (since_ += n) > 4 * fs_ : fault == Asleep ? quiet_ > 3 * fs_ : fault != Deaf;
        if (take) { tone_ = param(1); since_ = 0; }
        if (fault != DeafList) key_ = param(3);
        const float t = target();
        if (fault == Blocky) g_ += 0.5f * (t * (1.f + 0.2f * (float)std::sin(0.37 * ++hold_)) - g_);
        const double fc = fault == Rate ? 0.05 * fs_ : 200.0 * std::pow(60.0, tone_) * (bright_ > 0.5f ? 1.0 : 0.2) * std::pow(16.0, key_ - 0.5);
        const float a = fc > 0.4 * fs_ ? 1.f : 1.f - (float)std::exp(-2 * 3.14159265 * fc / fs_), k = 1.f - (float)std::exp(-1.0 / (0.01 * fs_));
        for (int i = 0; i < n; ++i) {
            if (fault == Click || fault == SwitchClick) g_ = t; else if (fault != Blocky) g_ += k * (t - g_);
            a_ += k * (a - a_);
            for (int c = 0; c < 2; ++c) {
                float x = in[c][i];
                if (fault != PassNan && !(std::fabs(x) < 1e6f)) x = 0;
                if (fault == Stuck && x > 0.99f) stuck_ = true;
                Ch& s = ch_[c];
                s.z += a_ * (x - s.z);
                float y = g_ * s.z;
                if (fault == Alias) y = std::max(-0.1f, std::min(0.1f, y));
                if (fault == Dc) y += 0.02f;
                if (fault == Louder) y *= 2.f;
                if (fault == OneSided && c == 1) y *= 0.4f;
                if (fault == NoTail) { s.echo[s.p] = y + 0.99997f * s.echo[s.p]; y += s.echo[s.p]; s.p = (s.p + 1) % 64; }
                if (fault == Denormal) { for (float& q : s.den) { q = q * 0.9995f + x * 1e-3f; y += q * 1e-6f; } }
                if (stuck_) y *= 2.f;
                out[c][i] = y;
            }
        }
    }
    float target() const { return (float)std::pow(10.0, ((fault == Short ? gain_ + 0.93f * (param(0) - gain_) : param(0)) - 0.5) * 24 / 20); }
    struct Ch { float z = 0, echo[64] = {}, den[64] = {}; int p = 0; } ch_[2];
    double fs_ = 48000;
    float g_ = 1, a_ = 1, gain_ = 0, tone_ = 1, bright_ = 1, seen_ = 1, key_ = 0;    // (gain_: the knob at the last reset)
    double since_ = 0, quiet_ = 0;
    int hold_ = 0;
    bool stuck_ = false;
};

// The shared host code (common/core) needs a core that takes its time and looks around while it renders
class Probe : public PluginCore {
public:
    Probe() : PluginCore(2, kParams, 2, kPrograms, kTable) {}
    void prepare(double, int) override { clash = clash || inside; ++prepares; }
    void reset() override { clash = clash || inside; ++resets; }
    void process(const float* const*, float* const* out, int n) override {
        inside = true;
        seen.push_back({transport(), n});
        if (during) during();
        for (int c = 0; c < 2; ++c) std::memset(out[c], 0, sizeof(float) * (size_t)n);
        inside = false;
    }
    std::atomic<bool> inside{false}, clash{false};
    std::atomic<int> prepares{0}, resets{0};
    std::function<void()> during;
    struct Call { Transport t; int n; };
    std::vector<Call> seen;
};
struct ProbeHost { // one host block, as the wrappers do it
    Probe core;
    hosting::HostRenderer r;
    std::vector<float> l = std::vector<float>(4096), rr = l;
    ProbeHost() { r.init(&core, false); r.prepare(48000, 512); core.seen.reserve(64); }
    bool block(int n, const Transport& t = {}, hosting::ParamLanes* lanes = nullptr, hosting::ParamSink* sink = nullptr) {
        const bool entered = core.audioEnter();
        r.render(l.data(), rr.data(), l.data(), rr.data(), n, t, nullptr, lanes, sink, entered);
        if (entered) core.audioLeave();
        return entered;
    }
};
void sleepS(double s) { std::this_thread::sleep_for(std::chrono::duration<double>(s)); }

bool readFile(const char* path, std::vector<unsigned char>& d) {
    std::ifstream f(path, std::ios::binary);
    d.assign(std::istreambuf_iterator<char>(f), {});
    return !d.empty();
}
}

const PluginDescriptor& pluginDescriptor() {
    static const PluginDescriptor d = {"Toy", "test", "", "1.0.0", 1000, 0, {0, 0, 0, 0}, "Fx", false};
    return d;
}
PluginCore* createPluginCore() { return new Toy; }

int main(int argc, char** argv) {
    tk::init(argc, argv);
    // how many checks fail with a fault switched on (their messages are expected, so they are not counted)
    auto fails = [](Fault f, const std::function<void(const tk::CheckOpts&)>& check) {
        fault = f;
        const int before = tk::failures;
        std::printf("---- fault %d: %s\n", (int)f, f == None ? "must be clean" : "FAIL lines below are what we want");
        check({});
        const int n = tk::failures - before;
        tk::failures = before;
        fault = None;
        return n;
    };
    struct Case { const char* name; Fault f; std::function<void(const tk::CheckOpts&)> check; bool harmless = false; };
    const Case cases[] = {
        {"hostile/NaN", PassNan, [](const tk::CheckOpts& o) { tk::hostileInput(o); }},
        {"hostile/stuck level", Stuck, [](const tk::CheckOpts& o) { tk::hostileInput(o); }},
        {"blocks", Blocky, [](const tk::CheckOpts& o) { tk::blockInvariance(o); }},
        {"rates", Rate, [](const tk::CheckOpts& o) { tk::rateSweep(o); }},
        {"zipper", Click, [](const tk::CheckOpts& o) { tk::automationZipper(o); }},
        {"switch", SwitchClick, [](const tk::CheckOpts& o) { tk::CheckOpts q = o; q.setup = [](PluginCore* c) { if (c->currentProgram() == 1) c->setParam(0, 0.8f); }; tk::presetSwitchClick(q); }},
        {"loudness", Louder, [](const tk::CheckOpts& o) { tk::bypassLoudness(o); }},
        {"alias", Alias, [](const tk::CheckOpts& o) { tk::aliasReport(o); }},
        {"dc", Dc, [](const tk::CheckOpts& o) { tk::dcOffset(o); }},
        {"stereo", OneSided, [](const tk::CheckOpts& o) { tk::stereoCheck(o); }},
        {"alloc", Alloc, [](const tk::CheckOpts& o) { tk::processAllocates(o); }},
        {"turn", Deaf, [](const tk::CheckOpts& o) { tk::turnWhilePlaying(o); }},
        {"turn/only after a long rest", Asleep, [](const tk::CheckOpts& o) { tk::turnWhilePlaying(o); }},
        {"turn/switch in a pause", Sleepy, [](const tk::CheckOpts& o) { tk::turnWhilePlaying(o); }},
        {"turn/0.8 dB missing", Short, [](const tk::CheckOpts& o) { tk::turnWhilePlaying(o); }},
        {"turn/takes 4 s", Slow, [](const tk::CheckOpts& o) { tk::turnWhilePlaying(o); }, true},     // long tails, plugins that learn
        {"turnpreset", Deaf, [](const tk::CheckOpts& o) { tk::presetWhilePlaying(o); }},
        {"turnpreset/list", DeafList, [](const tk::CheckOpts& o) { tk::presetWhilePlaying(o); }},
        {"tail", NoTail, [](const tk::CheckOpts& o) { tk::tailDecays(o); }},
        {"tail/denormals", Denormal, [](const tk::CheckOpts& o) { tk::tailDecays(o); }},
    };
    const int n = (int)(sizeof cases / sizeof *cases);
    if (tk::section("detectors", n))
        for (int i = 0; i < n; ++i) {
            if (!tk::mine(i)) continue;
            // (inside a split section the checks would share their own items by the same shard: they must see all of them)
            tk::WholeItems whole;
            const int clean = fails(None, cases[i].check), bad = fails(cases[i].f, cases[i].check);
            std::printf("==== %s: clean %d failures, faulty %d\n", cases[i].name, clean, bad);
            TK_CHECK(clean == 0, "%s complains about a clean effect", cases[i].name);
            if (cases[i].harmless) TK_CHECK(bad == 0, "%s complains about something harmless", cases[i].name);
            else TK_CHECK(bad > 0, "%s does not notice its fault", cases[i].name);
        }
    if (tk::section("measuring")) {
        const double fs = 48000;
        std::vector<float> s((size_t)(2 * fs));
        for (size_t i = 0; i < s.size(); ++i) s[i] = (float)std::sin(2 * 3.14159265358979 * 997.0 * (double)i / fs);
        // BS.1770: a full-scale 997 Hz sine in both channels reads -3.01 + 3.01 = 0 LUFS
        const double l = tk::lufs(s, s, fs), m = tk::lufsMomentaryMax(s, s, fs);
        std::printf("997 Hz full scale stereo: %.2f LUFS, momentary %.2f\n", l, m);
        TK_CHECK(std::fabs(l) < 0.1 && std::fabs(m) < 0.1, "K-weighting is off");
        const auto a = tk::guitar(48000, 48000), b = tk::guitar(96000, 96000);
        double worst = 0;
        for (size_t i = 0; i < a.size(); ++i) worst = std::max(worst, (double)std::fabs(a[i] - b[2 * i]));
        std::printf("guitar signal: peak %.2f, worst difference between 48 and 96 kHz %.5f\n", tk::peakAbs(a), worst);
        TK_CHECK(worst < 1e-3 && tk::peakAbs(a) > 0.3 && tk::peakAbs(a) < 0.7, "guitar() depends on the sample rate");
        tk::CpuTimer t;
        const double t0 = tk::now();
        volatile double x = 1;
        while (tk::now() - t0 < 0.05) x = std::sqrt(x + 1);
        const double cpu = t.seconds();
        std::printf("CPU timer: %.1f ms for 50 ms of work\n", cpu * 1000);
        TK_CHECK(cpu > 0.01 && cpu < 0.06, "CPU timer: %.4f s", cpu);
    }
    if (tk::section("png")) {
        const int w = 300, h = 200;
        std::vector<uint32_t> px((size_t)w * h);
        for (int y = 0; y < h; ++y) for (int xx = 0; xx < w; ++xx) px[(size_t)y * w + xx] = (xx / 20 + y / 20) & 1 ? 0x102030u + (uint32_t)(xx * 7919 % 251) : 0xFF8000u;
        TK_CHECK(tk::writePng("testkit_selftest.png", px.data(), w, h), "writePng failed");
        std::vector<unsigned char> d;
        TK_CHECK(readFile("testkit_selftest.png", d) && d.size() > 100 && d.size() < (size_t)w * h * 3 / 2 && d[1] == 'P', "PNG: %d bytes", (int)d.size());
    }
    if (tk::section("gate", 3)) {
        if (tk::mine(0)) { // a host that sets us up again during a very long block: nothing is replaced before the block has ended
            ProbeHost h;
            h.core.during = [] { sleepS(3); };
            for (int what = 0; what < 2; ++what) {
                const int p0 = h.core.prepares, r0 = h.core.resets;
                std::thread audio([&] { h.block(64); });
                while (!h.core.inside) sleepS(0.001);
                const double t0 = tk::now();
                const bool ok = what ? h.r.reset() : h.r.prepare(44100, 256);
                std::printf("%s during a block of 3 s: %.2f s\n", what ? "reset" : "prepare", tk::now() - t0);
                TK_CHECK(ok && !h.core.clash && (what ? h.core.resets > r0 : h.core.prepares > p0), "%s ran inside a block", what ? "reset()" : "prepare()");
                audio.join();
            }
            h.core.during = nullptr;
            TK_CHECK(h.block(64), "no audio after prepare() and reset()");
        }
        if (tk::mine(1)) { // parameters do not wait for ever
            ProbeHost h;
            h.core.during = [] { sleepS(3); };
            std::thread audio([&] { h.block(64); });
            while (!h.core.inside) sleepS(0.001);
            const double t0 = tk::now();
            h.core.loadProgram(1);
            const double s = tk::now() - t0;
            TK_CHECK(h.core.inside && s > 1.5 && h.core.param(1) == kTable[3], "loadProgram() during a block of 3 s took %.2f s", s);
            audio.join();
        }
        if (tk::mine(2)) { // a host that calls back from inside process()
            ProbeHost h;
            bool prepared = true, resetDone = true;
            const int p0 = h.core.prepares;
            h.core.during = [&] { prepared = h.r.prepare(96000, 64); resetDone = h.r.reset(); h.core.loadProgram(1); };
            const double t0 = tk::now();
            TK_CHECK(h.block(64), "no audio");
            const double s = tk::now() - t0;
            TK_CHECK(s < 0.5, "a call from inside process() waited %.2f s for itself", s);
            TK_CHECK(!prepared && !resetDone && !h.core.clash && h.core.prepares == p0, "prepare() or reset() ran inside process()");
            TK_CHECK(h.core.currentProgram() == 1 && h.core.param(1) == kTable[3], "loadProgram() from inside process()");
            TK_CHECK(h.r.sampleRate() == 48000 && h.r.maxBlock() == 512, "a refused prepare() changed the sample rate");
            h.core.during = nullptr;
            TK_CHECK(h.r.prepare(96000, 64) && h.r.reset() && h.block(64), "the lock is stuck after a refused call");
            { PluginCore::ExclusiveScope ex(&h.core); TK_CHECK(!h.block(64), "audio during prepare()"); h.core.loadProgram(0); }
            TK_CHECK(h.block(64) && h.core.param(1) == kTable[1], "loadProgram() inside an exclusive scope");
        }
    }
    if (tk::section("transport")) { // split blocks: the position moves along, and the bar with it
        struct Sink : hosting::ParamSink { void setLaneValue(int, float) override {} } sink;
        for (int mode = 0; mode < 2; ++mode) { // long block / automation
            ProbeHost h;
            Transport t;
            t.valid = t.playing = t.barValid = t.looping = true;
            t.bpm = 120; t.tsNum = 3; t.tsDen = 4;
            const double q = 48000 * 60 / t.bpm; // samples per quarter note
            t.ppq = 12 - 100 / q; t.barPpq = 9; t.loopStart = 3; t.loopEnd = 12; // bar line and loop end 100 samples ahead
            hosting::ParamLanes lanes;
            lanes.prepare(2);
            if (mode) { lanes.begin(0, false, 0.f, 2); lanes.point(0, 0.f); lanes.point(511, 1.f); lanes.end(); }
            h.block(mode ? 512 : 2048, t, &lanes, &sink);
            int at = 0;
            TK_CHECK(h.core.seen.size() >= 4, "only %d parts", (int)h.core.seen.size());
            for (const Probe::Call& c : h.core.seen) {
                const double want = t.ppq + at / q, bar = at ? 3 * std::floor(want / 3 + 1e-9) : 9;
                TK_CHECK(std::fabs(c.t.ppq - want) < 1e-9 && std::fabs(c.t.barPpq - bar) < 1e-9, "sample %d: position %.5f (%.5f), bar %.3f (%.3f)", at, c.t.ppq, want, c.t.barPpq, bar);
                TK_CHECK(c.t.loopStart == 3 && c.t.loopEnd == 12 && c.t.looping && c.t.tsNum == 3, "sample %d: loop or time signature changed", at);
                at += c.n;
            }
            TK_CHECK(at == (mode ? 512 : 2048), "parts add up to %d", at);
        }
    }
    if (tk::section("sharding", 7)) {
        int n2 = 0;
        for (int i = 0; i < 7; ++i) if (tk::mine(i)) ++n2;
        TK_CHECK(n2 >= 1, "a part without items");
        tk::tallySum("items seen", n2, 7);
        tk::tallySpread("spread", n2, n2, 6);
    }
    return tk::finish("Testkit");
}
