#pragma once
// synth/voice_alloc.h - polyphonic / monophonic voice allocation (no DSP, no allocation).
//
// The allocator only decides WHICH voice plays WHAT; the engine owns the voices. Every MIDI
// call fills an array of VoiceEvent (at most N entries) that the engine applies in order:
//   Start   : start voice e.voice on e.note / e.velocity. e.stolen = the voice was still
//             sounding (engine should retrigger its envelopes from the current level, which our
//             Adsr does, or run a short Declick). e.prevNote = note it played before (glide
//             source), -1 if none. e.unison / e.unisonCount = index within the unison stack.
//   Legato  : mono/legato pitch change without retriggering envelopes (glide to e.note).
//   Release : note-off for e.voice (envelopes to release).
// The engine calls voiceFinished(v) when a voice's amp envelope reached idle, and may call
// setVoiceLevel(v, ampEnv) every block so stealing can prefer the quietest held voice. A voice whose
// level is still rising (attack) counts as loud: a new note must not be stolen by the next one.
//
// Poly stealing order (when no voice is free):
//   1. the oldest voice in release (released longest ago)
//   2. among sustained-by-pedal / held voices: the quietest; ties (within 0.05) -> oldest
// Re-pressing a note that is still sounding (released or pedal-sustained) reuses its voices.
// Mono modes keep a 16-note stack with last-note priority: releasing the top note returns to
// the previous still-held note (Legato event in Legato mode, retriggered Start in Mono mode).
// setMode / setUnison / setMaxVoices may be called while notes are held: the later note-offs still
// release every voice.
// Sustain pedal (CC64) holds gates in all modes; pedal-up releases what is no longer held.
#include <cstdint>

namespace synth {

struct VoiceEvent {
    enum Type : uint8_t { Start, Legato, Release };
    Type type;
    bool stolen;
    int8_t unison, unisonCount;
    int voice, note, prevNote;
    float velocity;
};

template <int N> class VoiceAllocator {
public:
    enum class Mode { Poly, Mono, Legato };
    static constexpr int kMaxVoices = N;
    static constexpr int kStack = 16;

    struct Slot {
        int note = -1, lastNote = -1;
        float velocity = 0, level = 0;
        bool active = false;      // sounding (until voiceFinished)
        bool gate = false;        // key (or pedal) still holding it
        bool sustained = false;   // key released but pedal down
        bool rising = false;      // reported level has only gone up since the start
        float raw = -1;           // last reported level, -1 = none since the start
        uint32_t startAge = 0, releaseAge = 0;
    };

    VoiceAllocator() { reset(); }
    void reset() {
        for (auto& s : slots_) s = Slot{};
        stackSize_ = 0; pedal_ = false; age_ = 0; monoNote_ = -1;
    }
    void setMode(Mode m) {
        if ((m == Mode::Poly) != (mode_ == Mode::Poly)) { stackSize_ = 0; monoNote_ = -1; }   // stale in the other mode
        mode_ = m;
    }
    Mode mode() const { return mode_; }
    // voices per note (1..N); poly note capacity becomes maxVoices / unison
    void setUnison(int k) { unison_ = k < 1 ? 1 : (k > N ? N : k); }
    int unison() const { return unison_; }
    void setMaxVoices(int n) { maxVoices_ = n < 1 ? 1 : (n > N ? N : n); }
    int maxVoices() const { return maxVoices_; }

    // ---- MIDI. Each returns the number of events written to out (out must hold N events).
    int noteOn(int note, float velocity, VoiceEvent* out) {
        if (velocity <= 0.0f) return noteOff(note, out);
        return mode_ == Mode::Poly ? polyOn(note, velocity, out) : monoOn(note, velocity, out);
    }
    int noteOff(int note, VoiceEvent* out) {
        return mode_ == Mode::Poly ? polyOff(note, out) : monoOff(note, out);
    }
    int sustainPedal(bool down, VoiceEvent* out) {
        pedal_ = down;
        if (down) return 0;
        int n = 0;
        const bool all = mode_ != Mode::Poly && stackSize_ == 0;   // mono: no key left down
        for (int v = 0; v < N; ++v) {
            const Slot& s = slots_[v];
            if (s.active && s.gate && (s.sustained || all)) n += release(v, out + n);
        }
        if (all) monoNote_ = -1;
        return n;
    }
    // all notes off (CC123) - releases everything, clears the stack
    int allNotesOff(VoiceEvent* out) {
        int n = 0;
        stackSize_ = 0; monoNote_ = -1;
        for (int v = 0; v < N; ++v)
            if (slots_[v].active && slots_[v].gate) n += release(v, out + n);
        return n;
    }

    // ---- engine feedback
    void voiceFinished(int v) { Slot& s = slots_[v]; s.active = s.gate = s.sustained = false; s.note = -1; }
    void setVoiceLevel(int v, float level) {
        Slot& s = slots_[v];
        if (s.rising && s.raw >= 0.0f && level <= s.raw + 1e-5f) s.rising = false;   // attack is over
        s.raw = level;
        s.level = s.rising ? 1.0f : level;
    }

    const Slot& voice(int v) const { return slots_[v]; }
    bool pedal() const { return pedal_; }
    int heldNotes() const { return stackSize_; }
    int stackNote(int i) const { return stack_[i]; }    // 0 = oldest
    int monoNote() const { return monoNote_; }          // current mono note or -1
    int activeVoices() const { int c = 0; for (int v = 0; v < N; ++v) c += slots_[v].active; return c; }

private:
    Slot slots_[N];
    int stack_[kStack];
    float stackVel_[kStack];
    int stackSize_ = 0, unison_ = 1, maxVoices_ = N, monoNote_ = -1;
    bool pedal_ = false;
    uint32_t age_ = 0;
    Mode mode_ = Mode::Poly;

    int release(int v, VoiceEvent* out) {
        Slot& s = slots_[v];
        s.gate = false; s.sustained = false;
        s.releaseAge = ++age_;
        *out = VoiceEvent{VoiceEvent::Release, false, 0, 1, v, s.note, s.lastNote, 0.0f};
        return 1;
    }
    VoiceEvent start(int v, int note, float vel, int u, VoiceEvent::Type t = VoiceEvent::Start) {
        Slot& s = slots_[v];
        const bool stolen = s.active;
        const int prev = s.note >= 0 ? s.note : s.lastNote;
        s.note = note; s.lastNote = note; s.velocity = vel;
        s.active = true; s.gate = true; s.sustained = false;
        if (t == VoiceEvent::Start) { s.startAge = ++age_; s.level = 1.0f; s.raw = -1.0f; s.rising = true; }
        return VoiceEvent{t, stolen, (int8_t)u, (int8_t)unison_, v, note, prev, vel};
    }

    // ---------------- poly
    int pickVoice(const bool* taken) {
        // free voice first (prefer the one idle the longest -> its release tail is gone)
        int best = -1;
        for (int v = 0; v < maxVoices_; ++v)
            if (!taken[v] && !slots_[v].active) {
                if (best < 0 || slots_[v].releaseAge < slots_[best].releaseAge) best = v;
            }
        if (best >= 0) return best;
        // 1. oldest released
        for (int v = 0; v < maxVoices_; ++v) {
            const Slot& s = slots_[v];
            if (taken[v] || s.gate) continue;
            if (best < 0 || s.releaseAge < slots_[best].releaseAge) best = v;
        }
        if (best >= 0) return best;
        // 2. quietest held/sustained, ties -> oldest (pedal-sustained voices go before keys)
        for (int v = 0; v < maxVoices_; ++v) {
            if (taken[v]) continue;
            if (best < 0) { best = v; continue; }
            const Slot& s = slots_[v];
            const Slot& b = slots_[best];
            if (s.sustained != b.sustained) { if (s.sustained) best = v; continue; }
            if (s.level < b.level - 0.05f) best = v;
            else if (s.level <= b.level + 0.05f && s.startAge < b.startAge) best = v;
        }
        return best;
    }
    int polyOn(int note, float vel, VoiceEvent* out) {
        bool taken[N] = {};
        int n = 0;
        // reuse voices still playing this note
        for (int v = 0; v < maxVoices_ && n < unison_; ++v)
            if (slots_[v].active && slots_[v].note == note) {
                taken[v] = true;
                out[n] = start(v, note, vel, n);
                ++n;
            }
        while (n < unison_) {
            const int v = pickVoice(taken);
            if (v < 0) break;
            taken[v] = true;
            out[n] = start(v, note, vel, n);
            ++n;
        }
        return n;
    }
    int polyOff(int note, VoiceEvent* out) {
        int n = 0;
        for (int v = 0; v < N; ++v) {      // all of them: the voice limit may have been lowered meanwhile
            Slot& s = slots_[v];
            if (!s.active || !s.gate || s.note != note || s.sustained) continue;
            if (pedal_) s.sustained = true;
            else n += release(v, out + n);
        }
        return n;
    }

    // ---------------- mono / legato
    void stackRemove(int note) {
        int w = 0;
        for (int i = 0; i < stackSize_; ++i)
            if (stack_[i] != note) { stack_[w] = stack_[i]; stackVel_[w] = stackVel_[i]; ++w; }
        stackSize_ = w;
    }
    void stackPush(int note, float vel) {
        stackRemove(note);
        if (stackSize_ == kStack) {   // drop the oldest
            for (int i = 1; i < kStack; ++i) { stack_[i - 1] = stack_[i]; stackVel_[i - 1] = stackVel_[i]; }
            --stackSize_;
        }
        stack_[stackSize_] = note; stackVel_[stackSize_] = vel; ++stackSize_;
    }
    int monoVoices() const { return unison_ < maxVoices_ ? unison_ : maxVoices_; }
    int monoOn(int note, float vel, VoiceEvent* out) {
        const bool wasHeld = stackSize_ > 0 || (pedal_ && monoNote_ >= 0);
        stackPush(note, vel);
        monoNote_ = note;
        const bool legato = mode_ == Mode::Legato && wasHeld && slots_[0].active && slots_[0].gate;
        const int k = monoVoices();
        for (int u = 0; u < k; ++u) out[u] = start(u, note, vel, u, legato ? VoiceEvent::Legato : VoiceEvent::Start);
        return k;
    }
    int monoOff(int note, VoiceEvent* out) {
        const bool wasTop = stackSize_ > 0 && stack_[stackSize_ - 1] == note;
        stackRemove(note);
        // not the playing note: usually silent, but voices started in another mode or with a larger
        // unison may still hold it
        if (!wasTop) return note != monoNote_ ? polyOff(note, out) : 0;
        const int k = monoVoices();
        if (stackSize_ > 0) {
            // last-note priority: go back to the previous held note
            const int prev = stack_[stackSize_ - 1];
            const float vel = stackVel_[stackSize_ - 1];
            monoNote_ = prev;
            const VoiceEvent::Type t = mode_ == Mode::Legato ? VoiceEvent::Legato : VoiceEvent::Start;
            for (int u = 0; u < k; ++u) out[u] = start(u, prev, vel, u, t);
            return k;
        }
        if (pedal_) return 0;   // held by the pedal until it goes up
        monoNote_ = -1;
        int n = 0;
        for (int v = 0; v < N; ++v)
            if (slots_[v].active && slots_[v].gate && (v < k || slots_[v].note == note)) n += release(v, out + n);
        return n;
    }
};

} // namespace synth
