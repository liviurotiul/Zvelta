#pragma once
// What the CRATER test files share: a small host, one way to render a sound on its own, and one set of measurements.
#include <chrono>
#include <cstdio>
#include <functional>
#include <string>
#include <thread>

#include "checks.h"
#include "crater_core.h"
#include "testkit.h"

namespace crater_test {
using namespace crater;

// The other test files' sections, called from main()
void soundSections();        // crater_sounds_test.cpp: every sound against its promises
void technoSections();       // crater_techno_test.cpp: the frozen sounds, the TECHNO details
void guiSections();          // crater_gui_test.cpp
bool canDrop();              // crater_x11_test.cpp: Linux with a display
void dropSection();

constexpr float kQuiet = 1e-6f;      // -120 dBFS: below it only the ringing of the sample-rate conversion is left
constexpr int kClassic = 38, kGated = 41, kPump = 42, kBoom = 48, kTrailer = 50, kAir = 60, kVacuum = 61, kRevBomb = 74, kRumble = 84, kRevRumble = 94;

inline void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
template <class F> inline bool waitFor(F done, double ms) {
    for (const double t0 = nowMs(); !done(); sleepMs(2)) if (nowMs() - t0 > ms) return false;
    return true;
}
// 0.4 s of a made-up snare as a mono WAV in the temporary folder, under a name with an accent and a CJK character
std::string writeTestSnare(const char* name, int rate, int bits);
void removeTestSnares();

// ================================================================== a host
struct Note { double ppq; int note, vel; };
struct Host {
    std::unique_ptr<CraterCore> core{new CraterCore};
    double fs, bpm = 120, ppq = 0;
    int num = 4, den = 4, block = 256;
    bool playing = true, sendBar = true, looping = false;
    double loopStart = 0, loopEnd = 0;
    std::function<void(Host&, size_t)> onBlock;        // before each block, with the sample position
    std::vector<float> L, R;
    long long allocs = 0;                              // allocations inside process(), realtime only
    explicit Host(double rate = 48000, bool offline = true) : fs(rate) { core->setOffline(offline); core->prepare(fs, 4096); }
    Engine& engine() { return core->engine(); }
    void set(int p, float v) { core->setParam(p, v); }
    // Plays n samples. Notes are placed by ppq, each once, also in a loop
    void run(size_t n, const std::vector<Note>& notes) {
        L.assign(n, 0.f); R.assign(n, 0.f);
        std::vector<bool> done(notes.size(), false);
        for (size_t p = 0; p < n;) {
            if (onBlock) onBlock(*this, p);
            int m = (int)std::min<size_t>((size_t)block, n - p);
            const double spb = 60.0 / bpm * fs, bpb = num * 4.0 / std::max(1, den);
            if (looping && ppq + m / spb > loopEnd) m = std::max(1, std::min(m, (int)std::llround((loopEnd - ppq) * spb)));     // hosts split at the loop end
            std::vector<MidiEvent> ev;
            for (size_t i = 0; i < notes.size(); ++i) {
                const long long o = std::llround((notes[i].ppq - ppq) * spb);
                if (!done[i] && o >= 0 && o < m) { ev.push_back(tk::noteOn((int)o, notes[i].note, notes[i].vel)); done[i] = true; }
            }
            Transport t;
            t.valid = true; t.playing = playing; t.bpm = bpm; t.ppq = ppq; t.tsNum = num; t.tsDen = den;
            t.barValid = sendBar; t.barPpq = sendBar ? std::floor(ppq / bpb + 1e-9) * bpb : 0;
            t.looping = looping; t.loopStart = loopStart; t.loopEnd = loopEnd;
            core->setTransport(t);
            core->setMidi(ev.data(), (int)ev.size());
            float* out[2] = {L.data() + p, R.data() + p};
            if (core->offline()) core->process(nullptr, out, m);
            else { const tk::AllocGuard guard; core->process(nullptr, out, m); allocs += guard.count(); }
            core->setMidi(nullptr, 0);
            p += (size_t)m;
            if (playing) { ppq += m / spb; if (looping && ppq >= loopEnd - 0.5 / spb) ppq -= loopEnd - loopStart; }
        }
    }
    // Sleeps until the wall clock has caught up with sample p of a run that began at t0
    void pace(size_t p, double t0) const { const double ahead = (double)p / fs * 1000 - (nowMs() - t0); if (ahead > 1) sleepMs((int)ahead); }
    bool loud(size_t i, float thr) const { return std::fabs(L[i]) > thr || std::fabs(R[i]) > thr; }
    long long last(float thr = 0.f) const { for (size_t i = L.size(); i-- > 0;) if (loud(i, thr)) return (long long)i; return -1; }
    long long first(float thr = 0.f) const { for (size_t i = 0; i < L.size(); ++i) if (loud(i, thr)) return (long long)i; return -1; }
    bool finite() const { return tk::allFinite(L) && tk::allFinite(R); }
    double peak() const { return std::max(tk::peakAbs(L), tk::peakAbs(R)); }
    double db(double a, double b) const { return tk::rmsDb(L, (size_t)(a * fs), std::min(L.size(), (size_t)(b * fs))); }     // left, seconds
};
inline double maxDiff(const std::vector<float>& a, const std::vector<float>& b) { double d = 0; for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) d = std::max(d, (double)std::fabs(a[i] - b[i])); return d; }

// ================================================================== a sound on its own (velocity 127, SPACE at 0 dB)
struct Take { St full, dry; size_t stop = 0, land = 0, bytes = 0; double ms = 0; };       // swells: full = dry = fitted to `sec`
inline Take take(int note, const Snapshot& s, bool soft = false, double sec = 0) {        // sec = 0: a swell of one bar
    const int i = soundForNote(note);
    const auto r = renderSound(makeKey(i, soft, s), nullptr);
    Take t; t.stop = r->stop; t.land = r->land; t.ms = r->renderMs; t.bytes = r->bytes();
    if (sound(i).kind == K_SWELL) t.dry = playSwell(*r, sound(i), sec > 0 ? sec : s.milliBpb * 60.0 / s.milliBpm);
    else t.dry = r->dry.toSt();
    t.full = t.dry;
    if (sound(i).kind != K_SWELL) addTo(t.full, r->wet.toSt());
    return t;
}
inline St play(int note, const Snapshot& s, bool soft = false, double sec = 0) { return take(note, s, soft, sec).full; }

// ================================================================== measurements. Times in seconds, shares in percent
constexpr double kEnd = 1e4;
double power(const St& x, double a = 0, double b = kEnd);                       // sum of squares, both channels
double levelDb(const St& x, double a, double b);                                // RMS
double decay(const St& x, double down);                                         // from the start until the 50 ms level stays `down` dB under its maximum
double share(St x, double lo, double hi, double a = 0, double b = kEnd);        // of the power, between lo and hi Hz (0 = open)
double sideDb(St x, double a = 0, double b = kEnd, double hp = 0);              // side against mid
double lowCorr(St x);                                                           // L/R correlation under 150 Hz
double slopeHz(const St& x, double a, double b);                                // power-weighted RMS frequency
double bump(const St& x);                                                       // the tail's most prominent third-octave band over its neighbours (dB)
double keyRoot(int key, double lo);                                             // the KEY root in [lo, 2 lo) Hz
double centsOff(const St& x, double hz, double a, double b);                    // the strongest partial within +-90 cents of hz
// The largest isolated step after `from`: |4th difference| in 20 ms windows against the window's median (dB). Noise and
// reverb tails read 12 to 20, a cut in a sound that still rings reads 30 and more. A step whose 4th difference stays
// under -80 dBFS (the step itself under about -90) counts as 0.
struct Step { double db = 0, at = 0; };
Step stepIn(const Buf& L, const Buf& R, double from);

} // namespace crater_test
