#include "crater_engine.h"

#include <emmintrin.h>

namespace crater {

// ================================================================== musical time and curves
double swellTarget(double note, double bpm, double bpb, double bar) { return bar + std::ceil((note + kOnBarSec * bpm / 60.0 - bar) / bpb + 1e-9) * bpb; }
double riserTarget(double note, double bpm, double bpb, double bar, int bars) { return bar + (std::floor((note + kOnBarSec * bpm / 60.0 - bar) / bpb + 1e-9) + bars) * bpb; }
double velGain(int v) { v = std::max(1, std::min(127, v)); return dbg(-20.0 * std::pow(1.0 - (v - 1) / 126.0, 1.6)); }
double levelKnob(double v) { return 2.0 * v * v; }
double tailBeats(int step, double bpb) { const double b[] = {0, 0.5, 1, 2, bpb, 2 * bpb}; return b[std::max(0, std::min(5, step))]; }

// ================================================================== resampler
void Resampler::prepare(double hostRate) {
    tab_.assign((size_t)(kPhases + 1) * kTaps, 0.f);
    const double fc = std::min(1.0, hostRate / FS) * 22500.0 / 24000.0;     // cutoff re the buffer's Nyquist
    const auto i0 = [](double x) { double s = 1, t = 1; for (int k = 1; k < 32; ++k) { t *= x * x / (4.0 * k * k); s += t; } return s; };
    for (int p = 0; p <= kPhases; ++p) {
        double sum = 0;
        for (int k = 0; k < kTaps; ++k) {
            const double d = (double)p / kPhases + (kTaps / 2 - 1 - k), a = kPi * d * fc, w = d / (kTaps / 2);
            const double h = std::fabs(w) >= 1 ? 0 : fc * (std::fabs(a) < 1e-9 ? 1.0 : std::sin(a) / a) * i0(6.5 * std::sqrt(1 - w * w)) / i0(6.5);
            tab_[(size_t)p * kTaps + (size_t)k] = (float)h; sum += h;
        }
        for (int k = 0; k < kTaps; ++k) tab_[(size_t)p * kTaps + (size_t)k] = (float)(tab_[(size_t)p * kTaps + (size_t)k] / sum);   // exact unity at DC
    }
}
inline void Resampler::at(const float* l, const float* r, double pos, float& ol, float& orr) const {
    const ptrdiff_t c = (ptrdiff_t)std::floor(pos);
    const double fp = (pos - (double)c) * kPhases;
    const int ph = (int)fp;
    const __m128 f = _mm_set1_ps((float)(fp - ph));
    const float *k0 = tab_.data() + (size_t)ph * kTaps, *k1 = k0 + kTaps, *sl = l + c - (kTaps / 2 - 1), *sr = r + c - (kTaps / 2 - 1);
    __m128 a = _mm_setzero_ps(), b = a;
    for (int k = 0; k < kTaps; k += 4) {
        const __m128 u = _mm_loadu_ps(k0 + k), h = _mm_add_ps(u, _mm_mul_ps(f, _mm_sub_ps(_mm_loadu_ps(k1 + k), u)));
        a = _mm_add_ps(a, _mm_mul_ps(h, _mm_loadu_ps(sl + k))); b = _mm_add_ps(b, _mm_mul_ps(h, _mm_loadu_ps(sr + k)));
    }
    const __m128 lo = _mm_unpacklo_ps(a, b), hi = _mm_unpackhi_ps(a, b), s = _mm_add_ps(lo, hi), q = _mm_add_ps(s, _mm_movehl_ps(s, s));
    ol = _mm_cvtss_f32(q); orr = _mm_cvtss_f32(_mm_shuffle_ps(q, q, 1));
}

// ================================================================== swell shape
float SwellShape::level(double p) const {
    const double u = std::max(0.0, 1.0 - p / len_), d = 1.0 - u;
    const double curve = d <= 1e-6 ? 0.0 : r_->swell.startDb * (double)fexp2((float)r_->swell.exp * flog2((float)d));
    const double fit = q1_ * (u - 1.0) + q2_ * (u * u - 1.0);           // the tail's own shape re its end
    return (float)gain_ * fdbg((float)std::min(r_->swell.boostDb, curve - fit));
}
void SwellShape::next() {
    lv_[1] = lv_[0]; sd_[1] = sd_[0];
    --node_;
    const double p = (double)std::max<ptrdiff_t>(node_, 0) * Rendered::kHop, u = std::max(0.0, 1.0 - p / len_);
    lv_[0] = level(p);
    const auto& rt = r_->swell.ratio;
    const float ratio = rt.empty() ? 1.f : rt[std::min((size_t)std::max<ptrdiff_t>(node_, 0), rt.size() - 1)];
    const float g = std::min(1.9952623f, fdbg((float)(-20.0 + 14.0 * u * std::sqrt(u))) * ratio);      // S/M follows -20 -> -6 dB
    static const float a = (float)std::exp(-(double)Rendered::kHop / (0.05 * FS));
    y_ = y_ < 0 ? g : a * y_ + (1 - a) * g;
    sd_[0] = y_;
}
void SwellShape::start(const Rendered& r, double frames) {
    r_ = &r;
    len_ = std::max(16.0, std::min(frames, (double)r.dry.frames()));
    fadeIn_ = std::min(0.020 * FS, len_ * 0.25);
    // least-squares quadratic of the reversed tail's level (dB) over u: three numbers, so it cannot follow a lump
    const size_t hop = 480, w = 2400;
    const auto& f = r.swell.frameDb;
    size_t n = 0;
    while (n < f.size() && (double)(n * hop + w) <= len_) ++n;
    float mx = -1e30f;
    for (size_t k = 0; k < n; ++k) mx = std::max(mx, f[k]);
    double S[5] = {}, T[3] = {};
    for (size_t k = 0; k < n; ++k) {
        if (f[k] < mx - 60.f) continue;
        const double u = 1.0 - ((double)(k * hop) + 0.5 * w) / len_;
        double p = 1;
        for (int d = 0; d < 5; ++d) { S[d] += p; if (d < 3) T[d] += p * f[k]; p *= u; }
    }
    q1_ = q2_ = 0;
    if (len_ >= 4 * w) {
        const auto det = [](double a, double b, double c, double d, double e, double g, double h, double i, double j) { return a * (e * j - g * i) - b * (d * j - g * h) + c * (d * i - e * h); };
        const double D = det(S[0], S[1], S[2], S[1], S[2], S[3], S[2], S[3], S[4]);
        if (std::fabs(D) > 1e-12) {
            q1_ = det(S[0], T[0], S[2], S[1], T[1], S[3], S[2], T[2], S[4]) / D;
            q2_ = det(S[0], S[1], T[0], S[1], S[2], T[1], S[2], S[3], T[2]) / D;
        }
    }
    // one static gain: the last 100 ms at the section's K level, true peak under the ceiling
    gain_ = 1;
    const size_t nk = std::min({r.swell.kMid.size(), (size_t)(4800 / Rendered::kHop), (size_t)(len_ / Rendered::kHop)});
    double e = 0;
    for (size_t j = 0; j < nk; ++j) {
        const double p = ((double)j + 0.5) * Rendered::kHop, u = std::max(0.0, 1.0 - p / len_), g = level(p);
        const double sd = std::min(1.9952623, dbg(-20.0 + 14.0 * std::pow(u, 1.5)) * r.swell.ratio[j]);
        e += g * g * (r.swell.kMid[j] + sd * sd * r.swell.kSide[j]);
    }
    if (nk) gain_ = dbg(-15.0 - (-0.691 + 10 * std::log10(e / (double)nk + 1e-30)));
    const double pk = r.swell.peak * 1.12;                              // inter-sample margin
    if (pk * gain_ > dbg(kCeilDb)) gain_ = dbg(kCeilDb) / pk;
    node_ = (ptrdiff_t)std::ceil(len_ / Rendered::kHop) + 1;
    y_ = -1;
    next(); next();
}
inline void SwellShape::at(double p, float& level, float& side) {
    while (p < (double)node_ * Rendered::kHop && node_ > 0) next();
    const float f = std::min(1.f, std::max(0.f, (float)(p / Rendered::kHop - (double)node_)));
    level = lv_[0] + f * (lv_[1] - lv_[0]); side = sd_[0] + f * (sd_[1] - sd_[0]);
    const double in = len_ - p;
    if (in < fadeIn_) level *= in <= 0 ? 0.f : 0.5f - 0.5f * fcos2pi((float)(0.5 * in / fadeIn_));
    if (p < 48.0) level *= 0.5f - 0.5f * fcos2pi((float)(p / 96.0));    // 1 ms stop: the last sample before the bar is 0
}
St playSwell(const Rendered& r, const SoundDef& d, double seconds) {
    const double T = std::min(seconds, d.maxSec > 0 ? d.maxSec : seconds);
    SwellShape s; s.start(r, std::round(T * FS));
    const size_t n = (size_t)s.length();
    St t = r.dry.toSt(), o(n);
    for (size_t i = 0; i < n; ++i) {
        const size_t p = n - 1 - i;
        float g, w; s.at((double)p, g, w);
        const float m = 0.5f * (t.L[p] + t.R[p]), q = 0.5f * (t.L[p] - t.R[p]) * w;
        o.L[i] = g * (m + q); o.R[i] = g * (m - q);
    }
    return o;
}

// ================================================================== export or not
bool ExportGuess::step(double start, double idle, double audio) {
    const double wall = at_ < 0 ? 0 : std::max(0.0, start - at_);
    if (!on_) {
        lead_ = std::max(0.0, lead_ * std::exp(-wall / 5.0) - wall) + audio;
        if (lead_ > kLead) { on_ = true; a_ = idle_ = a2_ = wall2_ = 0; }
    } else {
        a_ += prev_; idle_ += idle; a2_ += prev_; wall2_ += wall;
        bool live = false;
        if (a_ >= 0.2) { live = idle_ >= 0.85 * a_; a_ = idle_ = 0; }
        if (wall2_ >= 0.6) { live = live || a2_ < 1.1 * wall2_; a2_ = wall2_ = 0; }
        if (live) { on_ = false; lead_ = 0; }
    }
    at_ = start; prev_ = audio;
    return on_;
}

// ================================================================== construction
Engine::Engine(const PluginCore& core) : core_(core), pool_(RenderPool::acquire()) {
    for (auto& t : lastOn_) t = -1e9;
    setup(48000);
    pool_->attach(this);
}
Engine::~Engine() {
    pool_->detach(this);                                                // no worker touches this instance from here on
    for (auto& v : voices_) freeVoice(v);                                // a voice may hold the last reference to a render its slot has replaced
    for (auto& s : slots_) for (auto& l : s) { delete l.pending.exchange(nullptr); delete l.active; delete l.onSpot; }
    freeDead();
    RenderPool::release();
}
void Engine::prepare(double fs, int) {
    setup(fs);
    played_ = false;
    waitPlayable();
}
// A song that was just opened has notes on its first bar. Never in process(), not for an export (it renders on demand),
// and all instances together spend 4 s at most, so that a big set still opens quickly.
void Engine::waitPlayable() {
    static std::mutex m;
    static double spent = 0, at = 0;                                        // ms; 5 % of the time passed is given back
    if (core_.offline()) return;
    const double t0 = nowMs();
    double allowed;
    { std::lock_guard<std::mutex> g(m); spent = std::max(0.0, spent - 0.05 * (t0 - at)); at = t0; allowed = std::min(1000.0, 4000.0 - spent); }
    uint64_t mask = used_.load(std::memory_order_relaxed);
    if (!mask) for (int i = 0; i < numSounds(); ++i)                        // nothing known: C1 and the main sounds on D, without the risers
        if (sound(i).kind != K_RISER && (!i || sound(i).note % 12 == 2)) mask |= 1ull << i;
    request_.fetch_or(mask, std::memory_order_relaxed);
    pool_->wake();
    while (nowMs() - t0 < allowed) {
        {
            std::lock_guard<std::mutex> g(pool_->mutex());
            poll(nowMs());
            bool ready = !commitNow_ && !loadWanted_ && !loading_;
            for (int i = 0; i < numSounds() && ready; ++i) if (mask >> i & 1) for (const Slot& s : slots_[i]) ready = ready && s.want == s.have;
            if (ready) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    std::lock_guard<std::mutex> g(m);
    spent += nowMs() - t0;
}
void Engine::setup(double fs) {
    fs_ = fs > 1000 ? fs : 48000;
    base_ = FS / fs_;
    rs_.prepare(fs_);
    const size_t dec = (size_t)((kChunk + 2) * std::max(1.0, base_) * 1.1) + 2 * Resampler::kTaps + 16;
    scratch_.assign(2 * dec + 9 * kChunk, 0.f);
    decL_ = scratch_.data(); decR_ = decL_ + dec;
    float* p = decR_ + dec;
    for (auto& m : mix_) { m = p; p += kChunk; }
    for (auto& m : tmp_) { m = p; p += kChunk; }
    env_ = p;
    space_ = (float)levelKnob(core_.param(P_SPACE)); volume_ = (float)levelKnob(core_.param(P_VOLUME));
    reset();
}
void Engine::reset() {
    for (auto& v : voices_) if (v.on) freeVoice(v);
    for (auto& t : lastOn_) t = -1e9;
    clock_ = 0; order_ = 0; running_ = false; still_ = 0; topPpq_ = -1e300; guess_.reset();
    for (auto& l : landing) l = 0;
}

// ================================================================== handles (audio thread)
void Engine::retire(Handle* h) {
    if (!h || --h->refs > 0) return;
    Handle* top = dead_.load(std::memory_order_relaxed);
    do h->next = top; while (!dead_.compare_exchange_weak(top, h, std::memory_order_release, std::memory_order_relaxed));
}
void Engine::freeDead() { for (Handle* h = dead_.exchange(nullptr, std::memory_order_acquire); h;) { Handle* n = h->next; delete h; h = n; } }
void Engine::installPending() {
    for (int i = 0; i < numSounds(); ++i)
        for (auto& s : slots_[i]) {
            if (!s.pending.load(std::memory_order_relaxed)) continue;
            Handle* h = s.pending.exchange(nullptr, std::memory_order_acquire);
            if (!h) continue;
            h->refs = 1;
            held_.fetch_add(h->r->bytes() - (s.active ? s.active->r->bytes() : 0), std::memory_order_relaxed);
            retire(s.active);
            s.active = h;
        }
}
void Engine::ref(Voice& v, int l, Handle* h) { if (h) ++h->refs; if (v.h[l]) retire(v.h[l]); v.h[l] = h; }
void Engine::freeVoice(Voice& v) { ref(v, 0, nullptr); ref(v, 1, nullptr); v.on = false; v.waiting = false; }

Snapshot Engine::liveSnapshot() const {
    Snapshot s;
    const auto pc = [&](int p) { return (int)std::lround(core_.param(p) * 100.0); };
    s.size = pc(P_SIZE); s.dark = pc(P_DARK); s.dirt = pc(P_DIRT); s.pump = pc(P_PUMP);
    s.key = (int)std::lround(core_.param(P_KEY) * 11.0); s.sub = core_.param(P_SUB) >= 0.5f;
    s.bars = 1 << (int)std::lround(core_.param(P_LENGTH) * 3.0);
    s.milliBpm = milliBpm_.load(std::memory_order_relaxed); s.milliBpb = milliBpb_.load(std::memory_order_relaxed);
    return s;
}
// Realtime: whatever is loaded. Offline: exactly what the current parameters ask for, rendered here if need be.
Engine::Handle* Engine::fetch(int snd, bool soft) {
    Slot& s = slots_[snd][soft];
    if (offline_) {
        Snapshot live = liveSnapshot();
        std::shared_ptr<const SnareFile> sn;
        if (sound(snd).deps & D_SNARE) {
            std::string path;
            {
                std::lock_guard<std::mutex> g(pool_->mutex());
                if ((loadWanted_ || loading_) && !snarePath_.empty()) path = snarePath_;
                sn = snare_;
            }
            if (!path.empty()) {                                        // the file is still being read: read it now
                sn = loadSnareFile(path);
                std::lock_guard<std::mutex> g(pool_->mutex());
                if (snarePath_ == path) { loadWanted_ = false; loaded(path, sn); }
            }
            if (core_.param(P_SNARE) >= 0.5f && sn) live.snare = sn->hash; else sn = nullptr;
        }
        const RenderKey k = makeKey(snd, soft, live);
        if (s.active && s.active->key == k) return s.active;
        if (!s.onSpot || s.onSpot->key != k) {
            if (auto r = pool_->renderNow(k, sn)) {
                Handle* h = new Handle; h->r = r; h->key = k; h->refs = 1;
                retire(s.onSpot); s.onSpot = h;
            }
        }
        if (s.onSpot) return s.onSpot;
    }
    return s.active;
}

// ================================================================== voices
Engine::Voice* Engine::newVoice() {
    int busy = 0;
    Voice* quiet = nullptr; Voice* old = nullptr;
    for (auto& v : voices_) {
        if (!v.on || (v.rel >= 0 && v.relLen <= 0.012 * fs_)) continue;      // free, or already on its way out
        ++busy;
        const bool pending = sound(v.snd).kind != K_HIT && v.rem > 0;
        if (pending) continue;                                              // never steal a swell or riser before it lands
        if (v.rel >= 0 && (!quiet || v.level < quiet->level)) quiet = &v;
        if (!old || order_ - v.order > order_ - old->order) old = &v;
    }
    if (busy >= kVoices) { Voice* s = quiet ? quiet : old; if (!s) return nullptr; release(*s, 0.005); }
    for (auto& v : voices_) if (!v.on) return &v;
    Voice* s = &voices_[0];                                                  // all ghosts busy: cut the one closest to silence
    for (auto& v : voices_) if (v.rel >= 0 && (s->rel < 0 || v.relLen - v.rel < s->relLen - s->rel)) s = &v;
    freeVoice(*s);
    return s;
}
void Engine::release(Voice& v, double sec) {
    const int n = std::max(1, (int)std::lround(sec * fs_));
    if (v.waiting) { freeVoice(v); return; }
    if (v.rel >= 0 && v.relLen - v.rel <= n) return;                        // already fading faster
    if (v.rel >= 0) { v.gain *= 0.5f + 0.5f * fcos2pi(0.5f * (float)v.rel / (float)v.relLen); }
    v.rel = 0; v.relLen = n;
}
// Leaves a fading copy of v behind, so v itself can jump to another position
void Engine::toGhost(Voice& v, double sec) {
    for (auto& g : voices_) {
        if (g.on || &g == &v) continue;
        Handle *a = v.h[0], *b = v.h[1];
        if (a) ++a->refs;
        if (b) ++b->refs;
        g = v;
        release(g, sec);
        return;
    }
}
// Layers and level of a voice whose buffers are (now) there. false: not yet
bool Engine::attachBuffers(Voice& v) {
    const SoundDef& d = sound(v.snd);
    const bool layered = d.vel == V_DRIVE || d.vel == V_PUMP;
    float hard = layered ? std::min((float)smooth01((v.vel - 50) / 70.0), 1.f - v.softMix) : 1.f;
    Handle* a = hard > 0.f || !layered ? fetch(v.snd, false) : nullptr;
    Handle* b = hard < 1.f ? fetch(v.snd, true) : nullptr;
    if (!a && !b) a = layered ? fetch(v.snd, hard <= 0.f ? false : true) : nullptr;
    if (!a && !b) return false;
    double stretch = 1;
    if (d.kind == K_RISER) {                                                // another length would arrive wrong; another tempo is played to fit
        const Snapshot s = liveSnapshot();
        const RenderKey& k = a->key;
        if (k.milliBpb != s.milliBpb || k.bars != s.bars) return false;
        const double q = (double)s.milliBpm / (double)k.milliBpm, off = std::fabs(q - 1);
        if (off <= 0.01) stretch = q;                                       // lean on the speed (17 cents at most)
        else if (off > 0.10 || (double)v.t < 0.5 * fs_) return false;       // wait for the right one; if the tempo won't rest, only its end fits
    }
    if (!b) hard = 1.f; else if (!a) hard = 0.f;
    if (a && a == b) b = nullptr;
    ref(v, 0, a); ref(v, 1, b);
    v.lw[0] = b ? hard : 1.f; v.lw[1] = b ? 1.f - hard : 0.f;
    if (!a) { ref(v, 0, b); ref(v, 1, nullptr); v.lw[0] = 1; v.lw[1] = 0; }
    const Rendered& r = *v.h[0]->r;
    if (d.kind == K_SWELL) v.swell.start(r, std::min(v.left, d.maxSec > 0 ? d.maxSec * FS : v.left));
    if (d.kind == K_RISER) {
        if (stretch != 1) { v.left = (double)v.rem * base_ * stretch; v.step = base_ * stretch; }
        v.pos = (double)r.land - v.left;
    }
    v.waiting = false; v.t = 0;
    return true;
}
static float hash01(uint32_t x) { x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16; return (float)(x >> 8) * (1.f / 16777216.f); }

void Engine::noteOn(int snd, int vel, int offset) {
    const SoundDef& d = sound(snd);
    vel = std::max(1, std::min(127, vel));
    hits[(size_t)snd].store(((hits[(size_t)snd].load(std::memory_order_relaxed) >> 8) + 1) << 8 | (uint32_t)vel, std::memory_order_relaxed);
    lastSound.store(snd, std::memory_order_relaxed);
    lastSection_.store(d.section, std::memory_order_relaxed);
    used_.fetch_or(1ull << snd, std::memory_order_relaxed);
    const double now = clock_ + offset / fs_, since = now - lastOn_[snd];
    lastOn_[snd] = now;
    // choke
    for (auto& v : voices_) {
        if (!v.on || v.rel >= 0) continue;
        const SoundDef& o = sound(v.snd);
        if (o.section != d.section) continue;
        const bool pending = o.kind != K_HIT && v.rem > 0;
        if (v.snd == snd || (!pending && d.choke != CH_SELF && o.choke == d.choke)) release(v, d.vel == V_PUMP ? 0.006 : 0.008);
    }
    Voice* p = newVoice();
    if (!p) return;
    Voice& v = *p;
    v = Voice();
    v.on = true; v.snd = snd; v.vel = vel; v.order = ++order_; v.step = base_;
    v.gain = (float)velGain(vel);
    const float soft = 1.f - (float)(vel - 1) / 126.f;                       // 0 at 127
    if (d.vel == V_SIZE) v.wetGain = fdbg(-6.f * soft);
    if (d.vel == V_GAIN) v.tilt = v.tiltEnd = fdbg(-2.5f * soft) - 1.f;
    if (d.vel == V_RISE) v.tiltEnd = fdbg(-7.f * soft) - 1.f;
    const double ppq = blockPpq_ + offset / spb_;
    if (d.kind == K_HIT) {
        const int tail = (int)std::lround(core_.param(P_TAIL) * 5.0);
        const bool gate = core_.param(P_GATE) >= 0.5f;
        if (!(d.flags & F_NO_TAIL)) {
            double beats = tailBeats(tail, bpb_);
            const bool designGate = d.gateBeats > 0;
            if (!tail) beats = designGate ? d.gateBeats : gate ? 1.0 : 0.0;
            if (beats > 0) {
                const double T = beats * spb_;
                if (gate || designGate) { v.tailLen = std::max(0.020 * fs_, std::min(0.080 * fs_, 0.12 * T)); v.tailAt = T; }
                else { v.tailLen = 0.6 * T; v.tailAt = 0.4 * T; }           // a soft fade that ends at TAIL
            }
        }
        if (!(d.flags & F_FIXED) && since < 2.0) {                          // a repeat: never exactly the same hit twice
            const uint32_t s = (uint32_t)(int64_t)std::llround((running_ ? ppq * 960.0 : now * 1000.0)) * 2654435761u + (uint32_t)snd * 97u;
            v.step *= std::exp2((hash01(s) * 2.f - 1.f) * 8.0 / 1200.0);
            v.tilt = v.tiltEnd = (1.f + v.tilt) * fdbg((hash01(s ^ 0x5BD1E995u) - 0.5f)) - 1.f;
            if (d.section == S_BOMBS) {                                     // another strike of the same drum, another moment in the same hall
                v.wetGain *= fdbg((hash01(s ^ 0x1B873593u) * 2.f - 1.f) * 0.7f);
                v.softMix = 0.25f * hash01(s ^ 0x9E3779B9u);
            }
        }
        if (!attachBuffers(v)) { v.waiting = true; request_.fetch_or(1ull << snd, std::memory_order_relaxed); }     // for a moment, see renderVoice
        return;
    }
    // swells and risers: where is the bar line?
    const int bars = d.kind == K_RISER ? 1 << (int)std::lround(core_.param(P_LENGTH) * 3.0) : 1;
    v.gated = d.kind == K_RISER && core_.param(P_GATE) >= 0.5f;
    double beats;
    if (running_) {
        const Transport& t = core_.transport();
        v.target = d.kind == K_RISER ? riserTarget(ppq, bpm_, bpb_, barStart_, bars) : swellTarget(ppq, bpm_, bpb_, barStart_);
        const double eps = kOnBarSec * bpm_ / 60.0;
        if (t.looping && t.loopEnd > t.loopStart && ppq >= t.loopStart - eps && ppq < t.loopEnd) {
            const double end = ppq + eps < t.loopEnd ? t.loopEnd : 2 * t.loopEnd - t.loopStart;     // on the wrap: the next pass
            v.target = std::min(v.target, end);
        }
        beats = v.target - ppq;
        v.bar = (int)std::lround(barStart_ >= 0 && bpb_ > 0 ? v.target / bpb_ + 1 : 0);
    } else {
        v.freeRun = true;
        beats = bars * bpb_;
    }
    v.rem = v.remAtStart = std::max<int64_t>(1, std::llround(beats * spb_));
    v.left = (double)v.rem * base_;
    if (d.kind == K_RISER && beats < bars * bpb_ - kOnBarSec * 0.1 * bpm_ / 60.0) v.fadeInLen = (int)(0.030 * fs_);   // starts mid-curve
    if (!attachBuffers(v)) { v.waiting = true; request_.fetch_or(1ull << snd, std::memory_order_relaxed); }
}

// ================================================================== transport
void Engine::syncTransport(int n) {
    const Transport& t = core_.transport();
    if (t.valid && t.bpm >= 10.0 && t.bpm <= 999.0) bpm_ = t.bpm;            // else: the last known tempo
    if (t.valid && t.tsNum > 0 && t.tsDen > 0 && t.tsNum <= 64) bpb_ = std::min(32.0, t.tsNum * 4.0 / t.tsDen);
    spb_ = 60.0 / bpm_ * fs_;
    milliBpm_.store((int)std::lround(bpm_ * 1000.0), std::memory_order_relaxed);
    milliBpb_.store((int)std::lround(bpb_ * 1000.0), std::memory_order_relaxed);
    // "Playing" at a position that gets nowhere for a quarter of a second counts as stopped: no bar line would ever come.
    // (Inside a host block that was split the position does move, and then falls back.)
    const bool says = t.valid && t.playing && std::isfinite(t.ppq);
    if (!says) { topPpq_ = -1e300; still_ = 0; }
    else if (t.ppq > topPpq_ || t.ppq < topPpq_ - 0.05 - 64.0 / spb_) { topPpq_ = t.ppq; still_ = 0; }
    else still_ += (double)n / fs_;
    const bool run = says && still_ < 0.25;
    barStart_ = t.valid && t.barValid && std::isfinite(t.barPpq) ? t.barPpq : 0.0;
    const double was = nextPpq_;
    blockPpq_ = run ? t.ppq : 0.0;
    double shift = 0;
    bool lost = running_ && !run;
    if (run && running_) {
        const double d = t.ppq - was, L = t.loopEnd - t.loopStart, tol = 0.05 + 64.0 / spb_;
        if (std::fabs(d) > tol) { if (t.looping && L > 0 && std::fabs(d + L) < tol + (double)n / spb_) shift = -L; else lost = true; }
    }
    for (auto& v : voices_) {
        if (!v.on || v.freeRun || v.rem <= 0 || sound(v.snd).kind == K_HIT) continue;
        if (lost) { release(v, 0.050); v.freeRun = true; continue; }         // stop or relocation: the bar it was for is gone
        v.target += shift;
        const double want = (v.target - blockPpq_) * spb_, err = want - (double)v.rem;
        if (std::fabs(err) <= 1.0 || v.rel >= 0) continue;
        if (want < 1.0) { release(v, 0.010); continue; }
        const double st = v.left / want;
        v.rem = std::llround(want);
        if (std::fabs(st / base_ - 1.0) <= 0.01) v.step = st;                // tempo drift: lean on the speed, 17 cents at most
        else {                                                               // tempo jump: move to where the curve should be
            if (!v.waiting) { toGhost(v, 0.020); v.fadeIn = 0; v.fadeInLen = (int)(0.020 * fs_); }
            v.step = base_; v.left = want * base_;
            if (v.h[0]) { if (sound(v.snd).kind == K_RISER) v.pos = (double)v.h[0]->r->land - v.left; else v.swell.start(*v.h[0]->r, std::min(v.left, std::max(v.swell.length(), 1.0))); }
        }
    }
    running_ = run;
    nextPpq_ = blockPpq_ + (double)n / spb_;
}

// ================================================================== rendering
// Reads n samples of a part from `pos` on (frames), stepping forward or backwards, and adds them times g
void Engine::readPart(const Pcm& p, double pos, double step, int n, float g, float* l, float* r, bool back) {
    if (!p.frames() || g == 0.f) return;
    const double last = back ? pos - step * (n - 1) : pos + step * (n - 1), lo = std::min(pos, last), hi = std::max(pos, last);
    if (hi < 0 || lo >= (double)p.frames()) return;
    if (step == 1.0 && std::fabs(pos - std::round(pos)) < 1e-6) {           // 48 kHz: sample for sample
        const ptrdiff_t a = (ptrdiff_t)std::llround(lo);
        p.decode(a, (size_t)n, decL_, decR_);
        if (back) for (int i = 0; i < n; ++i) { l[i] += g * decL_[n - 1 - i]; r[i] += g * decR_[n - 1 - i]; }
        else for (int i = 0; i < n; ++i) { l[i] += g * decL_[i]; r[i] += g * decR_[i]; }
        return;
    }
    const ptrdiff_t a = (ptrdiff_t)std::floor(lo) - Resampler::kTaps / 2 + 1;
    const size_t m = (size_t)((ptrdiff_t)std::floor(hi) + Resampler::kTaps / 2 + 1 - a);
    p.decode(a, m, decL_, decR_);
    double x = pos - (double)a;
    const double st = back ? -step : step;
    for (int i = 0; i < n; ++i, x += st) { float o, q; rs_.at(decL_, decR_, x, o, q); l[i] += g * o; r[i] += g * q; }
}
void Engine::renderVoice(Voice& v, int n, float* dl, float* dr, float* wl, float* wr) {
    const SoundDef& d = sound(v.snd);
    const Kind kind = d.kind;
    // the land splits a chunk: a swell ends there
    if (v.waiting) {
        if (attachBuffers(v)) { if (kind != K_HIT) { v.fadeIn = 0; v.fadeInLen = (int)(0.030 * fs_); } }
        else {
            v.t += n;
            if (kind == K_HIT) { if ((double)v.t > kLateHitSec * fs_) freeVoice(v); return; }      // later than that it would only confuse
            request_.fetch_or(1ull << v.snd, std::memory_order_relaxed);
            v.rem -= n; v.left -= n * v.step;
            if (v.rem <= 0) freeVoice(v);
            return;
        }
    }
    const int live = kind == K_SWELL ? (int)std::min<int64_t>(n, v.rem) : n;
    for (int k = 0; k < 4; ++k) std::memset(tmp_[k], 0, sizeof(float) * (size_t)n);
    float *a = tmp_[0], *b = tmp_[1], *c = tmp_[2], *e = tmp_[3];
    for (int i = 0; i < n; ++i) env_[i] = v.gain;
    bool done = false;
    if (kind == K_SWELL) {
        const double len = v.swell.length();
        int s = 0;
        if (v.left - 1.0 > len - 1.0) s = (int)std::min<double>(live, std::ceil((v.left - len) / v.step - 1e-9));   // waits in silence first
        if (s < live) {
            const double p0 = v.left - s * v.step - 1.0;
            readPart(v.h[0]->r->dry, p0, v.step, live - s, 1.f, a + s, b + s, true);
            double p = p0;
            for (int i = s; i < live; ++i, p -= v.step) {
                float g, w; v.swell.at(std::max(0.0, p), g, w);
                const float m = 0.5f * (a[i] + b[i]), q = 0.5f * (a[i] - b[i]) * w;
                a[i] = g * (m + q); b[i] = g * (m - q);
            }
        }
        done = live == v.rem;
    } else {
        for (int l = 0; l < 2; ++l) {
            if (!v.h[l]) continue;
            readPart(v.h[l]->r->dry, v.pos, v.step, n, v.lw[l], a, b, false);
            readPart(v.h[l]->r->wet, v.pos, v.step, n, v.lw[l] * v.wetGain, c, e, false);
        }
        v.pos += n * v.step;
        const double end = (double)std::max(v.h[0]->r->frames, v.h[1] ? v.h[1]->r->frames : (size_t)0);
        done = v.pos >= end + 1;
        if (v.gated) {                                                      // GATE: the riser's hall stops on the bar too
            const float L = (float)(0.004 * fs_);
            for (int i = 0; i < n; ++i) { const float r = (float)(v.rem - 1 - i); if (r < L) { const float g = r <= 0 ? 0.f : 0.5f - 0.5f * fcos2pi(0.5f * r / L); c[i] *= g; e[i] *= g; } }
            done = done || v.rem <= n;
        }
    }
    // tilt: a one-pole split at 2.5 kHz with the highs scaled
    if (v.tilt != 0.f || v.tiltEnd != 0.f) {
        const float k = 1.f - fexp((float)(-2 * kPi * 2500.0 / fs_));
        float t = v.tilt;
        if (kind == K_RISER) t = v.tiltEnd * (float)smooth01(1.0 - v.left / std::max(1.0, 0.25 * (double)v.h[0]->r->land));
        float* ch[4] = {a, b, c, e};
        for (int j = 0; j < 4; ++j) { float z = v.z[j]; float* x = ch[j]; for (int i = 0; i < n; ++i) { z += k * (x[i] - z); x[i] += t * (x[i] - z); } v.z[j] = z; }
    }
    if (v.fadeIn < v.fadeInLen) { const float s = 0.5f / (float)v.fadeInLen; for (int i = 0; i < n && v.fadeIn < v.fadeInLen; ++i, ++v.fadeIn) env_[i] *= 0.5f - 0.5f * fcos2pi(s * (float)v.fadeIn); }
    if (v.tailAt >= 0 && (double)(v.t + n) > v.tailAt) {
        for (int i = 0; i < n; ++i) { const double u = ((double)(v.t + i) - v.tailAt) / v.tailLen; if (u > 0) env_[i] *= u >= 1 ? 0.f : 0.5f + 0.5f * fcos2pi((float)(0.5 * u)); }
        done = done || (double)(v.t + n) >= v.tailAt + v.tailLen;
    }
    if (v.rel >= 0) {
        const float s = 0.5f / (float)v.relLen;
        for (int i = 0; i < n; ++i, ++v.rel) env_[i] *= v.rel >= v.relLen ? 0.f : 0.5f + 0.5f * fcos2pi(s * (float)v.rel);
        done = done || v.rel >= v.relLen;
    }
    float pk = 0;
    for (int i = 0; i < n; ++i) {
        const float g = env_[i];
        const float x0 = g * a[i], x1 = g * b[i], x2 = g * c[i], x3 = g * e[i];
        dl[i] += x0; dr[i] += x1; wl[i] += x2; wr[i] += x3;
        const float q = std::fabs(x0) + std::fabs(x2); pk = q > pk ? q : pk;
    }
    v.level = pk;
    v.t += n;
    if (kind != K_HIT) { v.rem -= n; v.left -= n * v.step; }
    if (done) freeVoice(v);
}
void Engine::render(int n) {
    for (auto& m : mix_) std::memset(m, 0, sizeof(float) * (size_t)n);
    for (auto& v : voices_) if (v.on) renderVoice(v, n, mix_[0], mix_[1], mix_[2], mix_[3]);
}
void Engine::process(float* const* out, int n) {
    const double now = nowMs() * 0.001;
    const bool guess = guess_.step(now, now - blockEnd_, n / fs_), was = offline_;
    announced_ = announced_ || core_.offline();
    offline_ = core_.offline() || (guess && !announced_);
    if (was && !offline_) for (auto& s : slots_) for (auto& l : s) if (l.onSpot) { retire(l.onSpot); l.onSpot = nullptr; }
    played_.store(true, std::memory_order_relaxed);
    installPending();
    syncTransport(n);
    const float sp = (float)levelKnob(core_.param(P_SPACE)), vo = (float)levelKnob(core_.param(P_VOLUME));
    const float ks = 1.f - fexp((float)(-1.0 / (0.010 * fs_)));
    const MidiEvent* ev = core_.midiEvents();
    const int ne = core_.numMidiEvents();
    int e = 0, pos = 0;
    // clicks in the GUI play at the start of the block
    for (uint32_t r = audR_.load(std::memory_order_relaxed); r != audW_.load(std::memory_order_acquire); ++r) {
        const uint16_t q = audQ_[r % audQ_.size()].load(std::memory_order_relaxed);
        const int s = soundForNote(q >> 8);
        if (s >= 0) noteOn(s, q & 127, 0);
        audR_.store(r + 1, std::memory_order_release);
    }
    while (pos < n) {
        while (e < ne && ev[e].offset <= pos) {
            const MidiEvent& m = ev[e++];
            if (m.type() == 0x90 && m.data2 > 0) { const int s = soundForNote(m.data1); if (s >= 0) noteOn(s, m.data2, pos); }
            else if (m.type() == 0xB0 && m.data1 == 120) { for (auto& v : voices_) if (v.on) release(v, 0.010); }   // all sound off
        }
        int end = std::min(n, pos + kChunk);
        if (e < ne) end = std::min(end, std::max(pos + 1, (int)ev[e].offset));
        const int m = end - pos;
        render(m);
        for (int i = 0; i < m; ++i) {
            space_ += ks * (sp - space_); volume_ += ks * (vo - volume_);
            out[0][pos + i] = volume_ * (mix_[0][i] + space_ * mix_[2][i]);
            out[1][pos + i] = volume_ * (mix_[1][i] + space_ * mix_[3][i]);
        }
        pos = end;
    }
    clock_ += n / fs_;
    publish(out, n);
    blockEnd_ = nowMs() * 0.001;
}
void Engine::publish(float* const* out, int n) {
    uint32_t l[kMaxSounds] = {};
    for (int i = 0; i < kVoices; ++i) {
        const Voice& v = voices_[i];
        if (!v.on || v.rel >= 0 || v.rem <= 0 || sound(v.snd).kind == K_HIT) continue;
        const double p = 1.0 - (double)v.rem / (double)std::max<int64_t>(1, v.remAtStart);
        l[v.snd] = (uint32_t)(std::max(0, v.freeRun ? 0 : v.bar) & 0xFFFFF) << 12 | (1u + (uint32_t)(4000.0 * std::min(1.0, std::max(0.0, p))));
    }
    for (int i = 0; i < kMaxSounds; ++i) landing[(size_t)i].store(l[i], std::memory_order_relaxed);
    float pk = outPeak.load(std::memory_order_relaxed);
    for (int c = 0; c < 2; ++c) for (int i = 0; i < n; ++i) { const float a = std::fabs(out[c][i]); pk = a > pk ? a : pk; }
    outPeak.store(pk, std::memory_order_relaxed);
}

// ================================================================== GUI and host threads
void Engine::audition(int note, int vel) {
    const uint32_t w = audW_.load(std::memory_order_relaxed);
    if (w - audR_.load(std::memory_order_acquire) >= audQ_.size()) return;
    audQ_[w % audQ_.size()].store((uint16_t)(note << 8 | (vel & 127)), std::memory_order_relaxed);
    audW_.store(w + 1, std::memory_order_release);
}
bool Engine::setSnarePath(const std::string& p) {
    { std::lock_guard<std::mutex> g(pool_->mutex()); snarePath_ = p; snare_ = nullptr; snareHash_ = 0; loadWanted_ = !p.empty(); snareStatus_ = p.empty() ? SnareStatus::Synth : SnareStatus::Loading; }
    commitNow_ = true;
    pool_->wake();
    return true;
}
bool Engine::useSnareFile(const std::string& p) {
    const auto f = loadSnareFile(p);
    if (!f) return false;
    { std::lock_guard<std::mutex> g(pool_->mutex()); snarePath_ = p; snare_ = f; snareHash_ = 0; loadWanted_ = false; snareStatus_ = SnareStatus::Yours; }
    commitNow_ = true;
    pool_->wake();
    return true;
}
std::string Engine::snarePath() const { std::lock_guard<std::mutex> g(pool_->mutex()); return snarePath_; }
SoundStatus Engine::status(int i) const {
    if (readyMask_.load(std::memory_order_relaxed) >> i & 1) return SoundStatus::Ready;
    return sound(i).kind == K_RISER && !(used_.load(std::memory_order_relaxed) >> i & 1) ? SoundStatus::OnDemand : SoundStatus::Rendering;
}
bool Engine::waitReady(double sec) {
    const double end = nowMs() + sec * 1000;
    for (;;) {
        {
            std::lock_guard<std::mutex> g(pool_->mutex());
            poll(nowMs());
            Want w;
            if (!commitNow_ && !loadWanted_ && !loading_ && snap_ == seen_ && !nextWant([](const RenderKey&) { return false; }, w)) return true;
        }
        if (nowMs() > end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
}
// Extra state: [version u32][used sounds, one byte count + that many note numbers][snare hash u64][path length u32][path, UTF-8]
std::vector<uint8_t> Engine::extraState() const {
    std::vector<uint8_t> o;
    const auto put = [&](const void* p, size_t n) { const uint8_t* b = (const uint8_t*)p; o.insert(o.end(), b, b + n); };
    const uint32_t ver = 1;
    put(&ver, 4);
    const uint64_t u = used_.load(std::memory_order_relaxed);
    o.push_back(0);
    const size_t at = o.size() - 1;
    for (int i = 0; i < numSounds(); ++i) if (u >> i & 1) { o.push_back(sound(i).note); ++o[at]; }
    std::lock_guard<std::mutex> g(pool_->mutex());
    const uint64_t h = snare_ ? snare_->hash : snareHash_;
    const uint32_t n = (uint32_t)snarePath_.size();
    put(&h, 8); put(&n, 4); put(snarePath_.data(), n);
    return o;
}
void Engine::setExtraState(const void* data, size_t size) {
    const uint8_t* p = (const uint8_t*)data;
    uint64_t used = 0, hash = 0;
    uint32_t ver = 0, n = 0;
    std::string path;
    if (size >= 5) std::memcpy(&ver, p, 4);
    if (ver == 1) {
        size_t at = 5 + (size_t)p[4];
        if (at + 12 <= size) {
            for (size_t i = 5; i < at; ++i) { const int s = soundForNote(p[i]); if (s >= 0) used |= 1ull << s; }
            std::memcpy(&hash, p + at, 8); std::memcpy(&n, p + at + 8, 4);
            if (n <= size - at - 12 && n < 32768) path.assign((const char*)p + at + 12, n);
        }
    }
    used_.store(used, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> g(pool_->mutex());
        const bool same = path == snarePath_ && snare_ && snare_->hash == hash;
        if (!same) { snarePath_ = path; snare_ = nullptr; loadWanted_ = !path.empty(); snareStatus_ = path.empty() ? SnareStatus::Synth : SnareStatus::Loading; }
        snareHash_ = hash;
    }
    commitNow_ = true;                                                      // a loaded set starts rendering at once
    pool_->wake();
    if (!played_.load(std::memory_order_relaxed)) waitPlayable();           // the host is still opening the song
}

// ================================================================== render wishes (workers, pool lock held)
void Engine::poll(double now) {
    freeDead();
    Snapshot q = liveSnapshot();
    q.snare = core_.param(P_SNARE) >= 0.5f && snare_ ? snare_->hash : 0;
    const bool urgent = (request_.load(std::memory_order_relaxed) & ~readyMask_.load(std::memory_order_relaxed)) != 0;
    // debounce: 100 ms of rest or 250 ms of continuous movement
    Snapshot a = q, b = seen_;
    a.milliBpm = b.milliBpm = 0;
    if (a != b) { if (seen_ == snap_ || firstChange_ == 0) firstChange_ = now; changedAt_ = now; }
    if (q.milliBpm != seen_.milliBpm) tempoAt_ = now;
    if (std::abs(q.milliBpm - tempoRef_) > 100) { tempoRef_ = q.milliBpm; tempoMoved_ = now; }
    seen_ = q;
    const bool first = commitNow_.exchange(false) || !haveSnap_;
    Snapshot s = snap_;
    a = q; b = snap_; a.milliBpm = b.milliBpm = 0;
    if (first || (a != b && (now - changedAt_ >= 100 || now - firstChange_ >= 250))) { const int t = s.milliBpm; s = q; s.milliBpm = t; firstChange_ = now; }
    // tempo: exactly, once it has stood still for 300 ms. While it moves (automation, a synced clock that jitters) in
    // steps the workers can keep up with; what plays meanwhile leans on its speed. Somebody waits: only if the render
    // on its way could not be used (attachBuffers)
    const int off = std::abs(q.milliBpm - s.milliBpm);
    const double since = now - tempoSet_;
    if (off && (first || now - tempoAt_ >= 300
                || (urgent ? off > q.milliBpm / 100 && since >= 500
                           : off > 100 && (now - tempoMoved_ >= 300 || (since >= 800 && missing_.load(std::memory_order_relaxed) == 0) || since >= 2000)))) { s.milliBpm = q.milliBpm; tempoSet_ = now; }
    if (first || s != snap_) { snap_ = s; haveSnap_ = true; }
    updateWants();
}
void Engine::updateWants() {
    int missing = 0;
    uint64_t ready = 0, half = 0;                                           // half: the other layer is still missing
    const uint64_t used = used_.load(std::memory_order_relaxed);
    for (int i = 0; i < numSounds(); ++i) {
        const SoundDef& d = sound(i);
        for (int l = 0; l < 2; ++l) {
            Slot& s = slots_[i][l];
            if (l && d.vel != V_DRIVE && d.vel != V_PUMP) continue;
            s.want = makeKey(i, l != 0, snap_);
            const bool lazy = d.kind == K_RISER && !(used >> i & 1);        // risers: only once somebody played them
            if (s.want != s.have && !lazy) ++missing;
            if (s.want != s.have) half |= 1ull << i; else if (!l) ready |= 1ull << i;
        }
    }
    missing_.store(missing, std::memory_order_relaxed);
    readyMask_.store(ready, std::memory_order_relaxed);
    request_.fetch_and(~(ready & ~half), std::memory_order_relaxed);
}
bool Engine::nextWant(const std::function<bool(const RenderKey&)>& busy, Want& w) {
    w = Want();
    if (!haveSnap_ || core_.offline()) return false;                        // offline renders on demand; don't fight it for the CPU
    const uint64_t used = used_.load(std::memory_order_relaxed), req = request_.load(std::memory_order_relaxed);
    const int last = lastSound.load(std::memory_order_relaxed), sec = lastSection_.load(std::memory_order_relaxed);
    const bool wait = (loadWanted_ || loading_) && core_.param(P_SNARE) >= 0.5f;
    for (int i = 0; i < numSounds(); ++i) {
        const SoundDef& d = sound(i);
        if (wait && (d.deps & D_SNARE)) continue;
        const bool u = used >> i & 1, r = req >> i & 1;
        if (d.kind == K_RISER && !u && !r) continue;
        for (int l = 0; l < 2; ++l) {
            const Slot& s = slots_[i][l];
            if (!s.want.valid() || s.want == s.have) continue;
            const float p = (r ? 0.f : i == last ? 1.f : u ? 2.f : d.section == sec ? 3.f : 4.f) + (l ? 0.5f : 0.f) + 0.001f * (float)i;
            if (p < w.priority && !busy(s.want)) { w.key = s.want; w.priority = p; }
        }
    }
    if (!w.key.valid()) return false;
    w.snare = w.key.snare ? snare_ : nullptr;
    return true;
}
bool Engine::wants(const RenderKey& k) const {
    if (core_.offline()) return false;
    const Slot& s = slots_[k.sound][k.soft ? 1 : 0];
    return s.want == k && s.have != k;
}
void Engine::deliver(const RenderKey& k, const std::shared_ptr<const Rendered>& r) {
    Slot& s = slots_[k.sound][k.soft ? 1 : 0];
    Handle* h = new Handle; h->r = r; h->key = k;
    s.have = k;
    delete s.pending.exchange(h, std::memory_order_acq_rel);
    updateWants();
}
bool Engine::nextLoad(std::string& path) {
    if (!loadWanted_ || loading_) return false;
    loadWanted_ = false; loading_ = true; path = snarePath_;
    return true;
}
void Engine::loaded(const std::string& path, std::shared_ptr<const SnareFile> f) {
    loading_ = false;
    if (path != snarePath_) { loadWanted_ = !snarePath_.empty(); return; }  // another file came in the meantime
    snare_ = f;
    snareStatus_ = f ? SnareStatus::Yours : SnareStatus::Missing;
    commitNow_ = true;
}

} // namespace crater
