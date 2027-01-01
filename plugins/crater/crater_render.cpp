#include "crater_render.h"
#include "crater_chains.h"

#include <chrono>
#include <cstdio>
#include <emmintrin.h>
#include <filesystem>
#include <fstream>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include "core/plugin_core.h"

namespace crater {

double nowMs() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// ================================================================== sound registry
namespace {
struct Registry {
    std::vector<SoundDef> defs;
    int8_t byNote[128];
    Registry() {
        for (const SoundTable& t : {bombSounds(), impactSounds(), riserSounds(), swellSounds(), technoSounds()}) defs.insert(defs.end(), t.defs, t.defs + t.count);
        for (auto& b : byNote) b = -1;
        for (size_t i = 0; i < defs.size(); ++i) byNote[defs[i].note] = (int8_t)i;
    }
};
const Registry& registry() { static const Registry* r = new Registry; return *r; }
} // namespace
int numSounds() { return (int)registry().defs.size(); }
const SoundDef& sound(int i) { return registry().defs[(size_t)i]; }
int soundForNote(int note) { return note >= 0 && note < 128 ? registry().byNote[note] : -1; }

// ================================================================== Pcm
void Pcm::encode(const St& s, float gain) {
    frames_ = s.size();
    stereo_ = frames_ && std::memcmp(s.L.data(), s.R.data(), frames_ * sizeof(float)) != 0;
    const size_t nb = (frames_ + kBlock - 1) / kBlock, ch = stereo_ ? 2 : 1;
    data_.assign(nb * kBlock * ch, 0);
    scale_.assign(nb, 0.f);
    data_.shrink_to_fit(); scale_.shrink_to_fit();
    for (size_t b = 0; b < nb; ++b) {
        const size_t a = b * kBlock, n = std::min(kBlock, frames_ - a);
        float mx = 0;
        for (size_t c = 0; c < ch; ++c) { const float* x = (c ? s.R : s.L).data() + a; for (size_t i = 0; i < n; ++i) mx = std::max(mx, std::fabs(x[i])); }
        if (mx < 1e-9f) continue;
        const float k = 32767.f / mx;
        scale_[b] = gain * mx / 32767.f;
        for (size_t c = 0; c < ch; ++c) { const float* x = (c ? s.R : s.L).data() + a; int16_t* d = data_.data() + (b * ch + c) * kBlock; for (size_t i = 0; i < n; ++i) d[i] = (int16_t)std::lrintf(x[i] * k); }
    }
}
static void unpack(const int16_t* s, size_t n, float g, float* o) {
    size_t i = 0;
    const __m128 k = _mm_set1_ps(g);
    for (; i + 8 <= n; i += 8) {
        const __m128i v = _mm_loadu_si128((const __m128i*)(s + i)), sg = _mm_srai_epi16(v, 15);
        _mm_storeu_ps(o + i, _mm_mul_ps(k, _mm_cvtepi32_ps(_mm_unpacklo_epi16(v, sg))));
        _mm_storeu_ps(o + i + 4, _mm_mul_ps(k, _mm_cvtepi32_ps(_mm_unpackhi_epi16(v, sg))));
    }
    for (; i < n; ++i) o[i] = g * (float)s[i];
}
void Pcm::decode(ptrdiff_t a, size_t n, float* l, float* r) const {
    size_t o = 0;
    if (a < 0) { const size_t z = std::min(n, (size_t)-a); std::memset(l, 0, z * 4); if (r) std::memset(r, 0, z * 4); o = z; a += (ptrdiff_t)z; }
    const size_t ch = stereo_ ? 2 : 1;
    while (o < n && (size_t)a < frames_) {
        const size_t b = (size_t)a / kBlock, i = (size_t)a % kBlock, m = std::min(std::min(kBlock - i, n - o), frames_ - (size_t)a);
        const int16_t* d = data_.data() + b * ch * kBlock + i;
        unpack(d, m, scale_[b], l + o);
        if (r) { if (stereo_) unpack(d + kBlock, m, scale_[b], r + o); else std::memcpy(r + o, l + o, m * 4); }
        o += m; a += (ptrdiff_t)m;
    }
    if (o < n) { std::memset(l + o, 0, (n - o) * 4); if (r) std::memset(r + o, 0, (n - o) * 4); }
}
St Pcm::toSt() const { St s(frames_); decode(0, frames_, s.L.data(), s.R.data()); return s; }

// ================================================================== keys
RenderKey makeKey(int i, bool soft, const Snapshot& s) {
    RenderKey k;
    const SoundDef& d = sound(i);
    k.sound = (uint8_t)i;
    k.soft = soft && (d.vel == V_DRIVE || d.vel == V_PUMP);
    if (d.deps & D_SIZE) k.size = (uint8_t)s.size;
    if (d.deps & D_DARK) k.dark = (uint8_t)s.dark;
    if (d.deps & D_DIRT) k.dirt = (uint8_t)s.dirt;
    if (d.deps & D_PUMP) k.pump = (uint8_t)s.pump;
    if (d.deps & D_KEY) k.key = (uint8_t)s.key;
    if (d.deps & D_SNARE) { k.snare = s.snare; if (!s.snare) k.key = (uint8_t)s.key; }   // the SYNTH snare is tuned to KEY
    if (d.deps & D_TEMPO) { k.milliBpm = s.milliBpm; k.milliBpb = (int16_t)s.milliBpb; }
    if (d.deps & D_LENGTH) k.bars = (uint8_t)s.bars;
    k.sub = (uint8_t)s.sub;
    return k;
}
Macros keyMacros(const RenderKey& k) {
    Macros m;
    const uint32_t d = sound(k.sound).deps;
    if (d & D_SIZE) m.size = k.size / 100.0;
    if (d & D_DARK) m.dark = k.dark / 100.0;
    if (d & D_DIRT) m.dirt = k.dirt / 100.0 * (k.soft ? 0.7 : 1.0);
    if (d & D_PUMP) m.pump = k.pump / 100.0;
    if (d & D_KEY) m.key = k.key;
    m.sub = k.sub != 0;
    if (d & D_TEMPO) { m.bpm = k.milliBpm / 1000.0; m.bpb = k.milliBpb / 1000.0; }
    if (d & D_LENGTH) m.bars = k.bars;
    return m;
}

// ================================================================== snares
std::shared_ptr<const St> synthSource(int key, bool soft) {
    struct Take { int id; std::shared_ptr<const St> s; };
    static std::mutex m;
    static std::vector<Take> cache;                          // the 4 last used: two keys, both layers
    const int id = std::max(0, std::min(11, key)) * 2 + (soft ? 1 : 0);
    std::lock_guard<std::mutex> g(m);
    for (size_t i = 0; i < cache.size(); ++i) if (cache[i].id == id) { std::rotate(cache.begin(), cache.begin() + (ptrdiff_t)i, cache.begin() + (ptrdiff_t)i + 1); return cache[0].s; }
    auto s = std::make_shared<const St>(drumSnare(id / 2, soft));
    cache.insert(cache.begin(), {id, s});
    if (cache.size() > 4) cache.pop_back();
    return s;
}
namespace {
bool readWav(const std::string& utf8Path, St& out, double& rate, uint64_t& hash) {
    std::ifstream f(std::filesystem::u8path(utf8Path), std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    const std::streamoff sz = f.tellg();
    if (sz < 44 || sz > (std::streamoff)64 << 20) return false;
    std::vector<uint8_t> d((size_t)sz);
    f.seekg(0);
    if (!f.read((char*)d.data(), sz)) return false;
    if (std::memcmp(d.data(), "RIFF", 4) || std::memcmp(d.data() + 8, "WAVE", 4)) return false;
    hash = 0xCBF29CE484222325ull;
    for (uint8_t b : d) hash = (hash ^ b) * 0x100000001B3ull;
    if (!hash) hash = 1;                                     // 0 means SYNTH
    const auto u16 = [&](size_t p) { return (uint32_t)d[p] | (uint32_t)d[p + 1] << 8; };
    const auto u32 = [&](size_t p) { return u16(p) | u16(p + 2) << 16; };
    uint32_t tag = 0, ch = 0, sr = 0, align = 0, bits = 0;
    size_t pcm = 0, bytes = 0;
    for (size_t p = 12; p + 8 <= d.size();) {
        const size_t len = u32(p + 4), avail = d.size() - p - 8;
        if (!std::memcmp(&d[p], "fmt ", 4) && len >= 16 && avail >= 16) {
            tag = u16(p + 8); ch = u16(p + 10); sr = u32(p + 12); align = u16(p + 20); bits = u16(p + 22);
            if (tag == 0xFFFE && len >= 26 && avail >= 26) tag = u16(p + 32);
        } else if (!std::memcmp(&d[p], "data", 4)) { pcm = p + 8; bytes = std::min(len, avail); }
        if (len > avail) break;
        p += 8 + len + (len & 1);
    }
    const uint32_t bs = bits / 8;
    if (!pcm || ch < 1 || ch > 64 || sr < 4000 || sr > 768000 || align != ch * bs) return false;
    if (!((tag == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) || (tag == 3 && (bits == 32 || bits == 64)))) return false;
    const size_t n = std::min(bytes / align, (size_t)sr * 20);
    out = St(n); rate = sr;
    for (size_t i = 0; i < n; ++i)
        for (uint32_t c = 0; c < 2; ++c) {
            const uint8_t* q = &d[pcm + i * align + (c < ch ? c : 0) * bs];
            double v;
            if (tag == 3) { if (bits == 32) { float x; std::memcpy(&x, q, 4); v = x; } else std::memcpy(&v, q, 8); if (!std::isfinite(v) || std::fabs(v) > 1e6) v = 0; }
            else if (bits == 8) v = (q[0] - 128) / 128.0;
            else if (bits == 16) v = (int16_t)(q[0] | q[1] << 8) / 32768.0;
            else if (bits == 24) v = (int32_t)((uint32_t)q[0] << 8 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 24) / 2147483648.0;
            else v = (int32_t)((uint32_t)q[0] | (uint32_t)q[1] << 8 | (uint32_t)q[2] << 16 | (uint32_t)q[3] << 24) / 2147483648.0;
            (c ? out.R : out.L)[i] = (float)v;
        }
    return n > 0;
}
} // namespace
std::shared_ptr<const SnareFile> loadSnareFile(const std::string& path) {
    try {
        auto f = std::make_shared<SnareFile>();
        St raw; double sr = 0;
        if (!readWav(path, raw, sr, f->hash)) return nullptr;
        St s = std::fabs(sr - FS) > 0.5 ? resample(raw, FS / sr) : std::move(raw);
        const double pk = peakAbs(s);
        if (pk < 1e-5) return nullptr;                       // silence is not a snare
        size_t on = 0;
        while (on < s.size() && std::max(std::fabs(s.L[on]), std::fabs(s.R[on])) <= pk * 0.05) ++on;
        on = on > secs(0.001) ? on - secs(0.001) : 0;
        s = sliceFrom(s, on);
        if (s.size() > secs(1.5)) { s.resize(std::min(s.size(), secs(1.65))); envMul(s, [](double t) { return 1.0 - rcos01((t - 1.5) / 0.15); }); }
        if (s.size() < secs(0.05)) s.resize(secs(0.05));
        normalize(s);
        f->data = std::move(s);
        return f;
    } catch (...) { return nullptr; }                        // bad path encoding, out of memory
}

// ================================================================== one render
namespace {
// Section loudness at velocity 127: the level every measured sound of the section reaches under the
// -1.2 dBTP ceiling. Bombs / impacts: max short-term; risers: K level of the last 1/4 beat; swells: of the last 100 ms.
constexpr double kTarget[kSections] = {-20.5433, -18.7943, -19.0, -15.0, -20.5433};   // techno: like the bombs, except the frozen F_PEAK sounds

St sumParts(const St& a, const St& b, size_t from = 0, size_t to = (size_t)-1) {
    to = std::min(to, std::max(a.size(), b.size()));
    St s(to > from ? to - from : 0);
    for (size_t i = from; i < std::min(to, a.size()); ++i) { s.L[i - from] = a.L[i]; s.R[i - from] = a.R[i]; }
    for (size_t i = from; i < std::min(to, b.size()); ++i) { s.L[i - from] += b.L[i]; s.R[i - from] += b.R[i]; }
    return s;
}
// Cuts both parts where their sum has fallen 84 dB under its peak (20 ms windows), with a 30 ms fade
void trimParts(RenderOut& o, const St& full, size_t keep) {
    const double lim = peakAbs(full) * dbg(-84.0);
    const size_t win = secs(0.02);
    size_t end = full.size();
    for (size_t e = full.size(); e > win; e -= win) {
        float a = 0;
        for (size_t i = e - win; i < e; ++i) a = std::max(a, std::max(std::fabs(full.L[i]), std::fabs(full.R[i])));
        if (a > lim) { end = e; break; }
    }
    end = std::max(keep, std::min(full.size(), end + win));
    for (St* s : {&o.dry, &o.wet}) {
        if (s->size() > end) s->resize(end);
        if (s->size() > keep) {
            if (s->size() == end) fadeOutAt(*s, end, std::min(0.030, (double)(end - keep) / FS));
            else trimTail(*s, -110.0, 5.0);                   // the shorter part (dry): drop its silent end
        }
    }
}
void levelStage(const SoundDef& d, const Macros& m, RenderOut& o, double& gainDb) {
    const size_t N = std::max(o.dry.size(), o.wet.size());
    if (d.kind == K_SWELL) { gainDb = 0; monoBelow(o.dry, 150); o.wet = St(); }   // levelled at playback for the length it gets
    else {
        St full = sumParts(o.dry, o.wet);
        double g = 0;
        if (d.flags & F_RAW) g = 0;
        else {
            const double ceil = kCeilDb - todb(truePeak(full));
            double ref = ceil;
            if (d.kind == K_RISER) {
                const size_t stop = o.stop ? o.stop : o.land, q = std::max(secs(0.05), (size_t)(0.25 * m.beat() * FS));
                ref = kTarget[S_RISERS] - kLevel(full, stop > q ? stop - q : 0, stop);
            } else if (!(d.flags & F_PEAK)) ref = kTarget[d.section] - maxShortTerm(full);
            g = std::min(ref, ceil);
            scale(o.dry, dbg(g)); scale(o.wet, dbg(g));
        }
        gainDb = g;
        trimParts(o, full, std::min(N, o.land));
    }
    if (!m.sub) {                                             // the kit owns the lows: everything above 120 Hz
        hpN(o.dry, 120, 4); hpN(o.wet, 120, 4);
        if (d.kind == K_RISER) fadeOutAt(o.dry, o.dry.size(), 0.004);
        if (d.kind == K_RISER && o.stop && o.stop < o.land) fadeOutAt(o.wet, o.wet.size(), 0.004);     // Vacuum: the hall stops too
        if (d.kind != K_SWELL) {                               // a high-pass raises the peaks of clipped sounds: back under the ceiling
            const double over = todb(truePeak(sumParts(o.dry, o.wet))) - kCeilDb;
            if (over > 0) { scale(o.dry, dbg(-over)); scale(o.wet, dbg(-over)); gainDb -= over; }
        }
    }
}
void analyseSwell(const RenderOut& o, Rendered& r) {
    const St& t = o.dry;
    auto& s = r.swell;
    s.startDb = o.swellDb; s.exp = o.swellExp; s.boostDb = o.swellBoostDb;
    const size_t n = t.size(), hop = secs(0.01), w = secs(0.05), H = Rendered::kHop;
    for (size_t a = 0; a + w <= n; a += hop) s.frameDb.push_back((float)(10 * std::log10(0.5 * (energy(t.L.data() + a, w) + energy(t.R.data() + a, w)) / (double)w + 1e-30)));
    St ms(n);
    for (size_t i = 0; i < n; ++i) { ms.L[i] = 0.5f * (t.L[i] + t.R[i]); ms.R[i] = 0.5f * (t.L[i] - t.R[i]); }
    St M = dual(ms.L), Sd = dual(ms.R);
    hpN(M, 200, 2);
    const Curve cm = rmsCurve(M, n, 0.1, H), cs = rmsCurve(Sd, n, 0.1, H);
    for (size_t j = 0; j < cm.v.size(); ++j) s.ratio.push_back((float)((cm.v[j] + 1e-12) / (cs.v[j] + 1e-12)));
    kWeight(ms);
    for (size_t j = 0; j < secs(0.12) / H && (j + 1) * H <= n; ++j) { s.kMid.push_back((float)(2 * energy(ms.L.data() + j * H, H) / H)); s.kSide.push_back((float)(2 * energy(ms.R.data() + j * H, H) / H)); }
    for (size_t i = 0; i < std::min(n, secs(0.1)); ++i) s.peak = std::max(s.peak, std::max(std::fabs(t.L[i]), std::fabs(t.R[i])));
}
} // namespace
void renderRaw(const RenderKey& k, const SnareFile* snare, const Cancel& cancel, RenderOut& out, double* gainDb) {
    ScopedFlushDenormals ftz;
    const SoundDef& d = sound(k.sound);
    RenderCtx c;
    c.m = keyMacros(k); c.soft = k.soft != 0; c.cancel = cancel;
    std::shared_ptr<const St> syn;
    if (d.deps & D_SNARE) { if (snare && k.snare) c.snare = &snare->data; else { syn = synthSource(k.key, c.soft); c.snare = syn.get(); c.synthSnare = true; } }
    double g = 0;
    d.render(c, out); c.check();
    if (d.flags & F_GRIT) grit(out, 2.0 * c.m.dirt - 1.0, d.section != S_BOMBS, cancel);
    levelStage(d, c.m, out, g);
    if (gainDb) *gainDb = g;
}
std::shared_ptr<const Rendered> renderSound(const RenderKey& k, const SnareFile* snare, const Cancel& cancel) {
    const double t0 = nowMs();
    auto r = std::make_shared<Rendered>();
    RenderOut o;
    renderRaw(k, snare, cancel, o, &r->gainDb);
    r->dry.encode(o.dry); r->wet.encode(o.wet);
    r->frames = std::max(o.dry.size(), o.wet.size());
    r->land = o.land; r->stop = o.stop ? o.stop : o.land;
    if (sound(k.sound).kind == K_SWELL) analyseSwell(o, *r);
    r->renderMs = nowMs() - t0;
    return r;
}

// ================================================================== pool
namespace {
std::mutex gPoolM;
RenderPool* gPool = nullptr;
int gPoolRefs = 0;
constexpr size_t kIdleStore = 32u << 20;    // unused renders kept while working (undo, preset flips) ...
constexpr double kIdleMs = 10000;           // ... and dropped, with the IR cache, after 10 quiet seconds
// A little behind the host's other threads, where that is safe. Not on Windows: there a thread below normal priority gets
// nothing at all on a fully busy machine (only a boost about every 4 s), and closing the plugin, an export or the window
// would wait that long for its lock or its end. Audio threads run far above normal anyway.
void lowPriority() {
#ifndef _WIN32
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 5);
#endif
}
// A host may unload the library while it forgot an instance: hold a reference to it as long as the threads run
void* pinModule() {
#ifdef _WIN32
    HMODULE h = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCSTR)(void*)&pinModule, &h);
    return h;
#else
    Dl_info i;
    return dladdr((void*)&pinModule, &i) && i.dli_fname ? dlopen(i.dli_fname, RTLD_NOW | RTLD_NOLOAD) : nullptr;
#endif
}
void unpinModule(void* h) {
#ifdef _WIN32
    if (h) FreeLibrary((HMODULE)h);
#else
    if (h) dlclose(h);
#endif
}
} // namespace
RenderPool* RenderPool::acquire() { std::lock_guard<std::mutex> g(gPoolM); if (gPoolRefs++ == 0) gPool = new RenderPool; return gPool; }
void RenderPool::release() {
    std::lock_guard<std::mutex> g(gPoolM);
    if (--gPoolRefs == 0) { void* mod = gPool->module_; delete gPool; gPool = nullptr; irCacheTrim(0); blockTrim(); unpinModule(mod); }
}
RenderPool::RenderPool() {
    module_ = pinModule();
    const int n = std::thread::hardware_concurrency() > 2 ? 2 : 1;
    for (int i = 0; i < n; ++i) {
        try { threads_.emplace_back([this] { run(); }); } catch (...) { break; }   // no threads: offline rendering still works
    }
}
RenderPool::~RenderPool() {
    { std::lock_guard<std::mutex> g(m_); stop_ = true; for (Job* j : jobs_) j->cancel = true; }
    cv_.notify_all();
    for (auto& t : threads_) t.join();
}
void RenderPool::attach(RenderClient* c) { { std::lock_guard<std::mutex> g(m_); clients_.push_back(c); } cv_.notify_all(); }
void RenderPool::detach(RenderClient* c) { std::lock_guard<std::mutex> g(m_); clients_.erase(std::remove(clients_.begin(), clients_.end(), c), clients_.end()); lastPoll_ = 0; }
std::shared_ptr<const Rendered> RenderPool::find(const RenderKey& k) { auto it = store_.find(k); if (it == store_.end()) return nullptr; it->second.used = ++tick_; return it->second.r; }
void RenderPool::insert(const RenderKey& k, const std::shared_ptr<const Rendered>& r) { store_[k] = {r, ++tick_}; trim(kIdleStore); }
size_t RenderPool::storeBytes() { std::lock_guard<std::mutex> g(m_); size_t b = 0; for (auto& e : store_) b += e.second.r->bytes(); return b; }
void RenderPool::trim(size_t maxIdle) {
    for (;;) {
        size_t idle = 0; auto old = store_.end();
        for (auto it = store_.begin(); it != store_.end(); ++it)
            if (it->second.r.use_count() == 1) { idle += it->second.r->bytes(); if (old == store_.end() || it->second.used < old->second.used) old = it; }
        if (idle <= maxIdle || old == store_.end()) return;
        store_.erase(old);
    }
}
std::shared_ptr<const Rendered> RenderPool::renderNow(const RenderKey& k, const std::shared_ptr<const SnareFile>& snare) {
    std::unique_lock<std::mutex> l(m_);
    for (;;) {
        if (auto r = find(k)) return r;
        Job* running = nullptr;
        for (Job* j : jobs_) if (j->key == k && !j->cancel) running = j;
        if (!running) break;
        ++running->waiters;                       // it must not be cancelled now
        const uint64_t id = running->id;
        done_.wait(l, [&] { return std::none_of(jobs_.begin(), jobs_.end(), [&](const Job* j) { return j->id == id; }); });
    }
    Job job; job.key = k; job.waiters = 1; job.id = ++jobId_;
    jobs_.push_back(&job);
    l.unlock();
    std::shared_ptr<const Rendered> r;
    for (int tries = 0; tries < 3 && !r; ++tries) {
        try { r = renderSound(k, snare.get()); } catch (...) { irCacheTrim(0); blockTrim(); }
    }
    l.lock();
    jobs_.erase(std::find(jobs_.begin(), jobs_.end(), &job));
    if (r) insert(k, r);
    done_.notify_all();
    return r;
}
void RenderPool::run() {
    lowPriority();
    std::unique_lock<std::mutex> l(m_);
    while (!stop_) {
        const double now = nowMs();
        if (now - lastPoll_ >= 12.0) {
            lastPoll_ = now;
            for (RenderClient* c : clients_) c->poll(now);
            for (Job* j : jobs_) {                // stop renders nobody waits for any more
                bool need = j->waiters > 0;
                for (RenderClient* c : clients_) need = need || c->wants(j->key);
                if (!need) j->cancel = true;
            }
        }
        // 1. snare files, 2. the most urgent missing render of all instances
        std::string path; RenderClient* loader = nullptr;
        for (RenderClient* c : clients_) if (c->nextLoad(path)) { loader = c; break; }
        if (loader) {
            l.unlock();
            auto f = loadSnareFile(path);
            l.lock();
            if (std::find(clients_.begin(), clients_.end(), loader) != clients_.end()) loader->loaded(path, f);
            idleSince_ = nowMs(); trimmed_ = false; lastPoll_ = 0;
            continue;
        }
        const auto busy = [&](const RenderKey& k) {
            for (Job* j : jobs_) if (j->key == k) return true;
            return std::find(failed_.begin(), failed_.end(), k) != failed_.end();
        };
        RenderClient::Want best, w;
        for (RenderClient* c : clients_) if (c->nextWant(busy, w) && w.priority < best.priority) best = w;
        if (!best.key.valid()) {
            if (!trimmed_ && now - idleSince_ > kIdleMs) { trimmed_ = true; trim(0); l.unlock(); irCacheTrim(0); blockTrim(); l.lock(); continue; }
            cv_.wait_for(l, std::chrono::milliseconds(12));
            continue;
        }
        std::shared_ptr<const Rendered> r = find(best.key);
        if (!r) {
            Job job; job.key = best.key; job.id = ++jobId_;
            jobs_.push_back(&job);
            l.unlock();
            bool failed = false;
            try { r = renderSound(best.key, best.snare.get(), Cancel{&job.cancel}); } catch (const Cancelled&) {} catch (...) { failed = true; }
            l.lock();
            jobs_.erase(std::find(jobs_.begin(), jobs_.end(), &job));
            if (r) insert(best.key, r);
            if (failed) { failed_.push_back(best.key); if (failed_.size() > 64) failed_.erase(failed_.begin()); }   // out of memory: don't loop on it
            done_.notify_all();
        }
        if (r) for (RenderClient* c : clients_) if (c->wants(best.key)) c->deliver(best.key, r);
        r.reset();
        trim(kIdleStore);
        idleSince_ = nowMs(); trimmed_ = false;
    }
}

} // namespace crater
