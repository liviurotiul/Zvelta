#include "plugin_core.h"
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#if defined(__SSE__) || defined(__x86_64__) || defined(_M_X64)
#define ZV_X86_FP 1
#include <xmmintrin.h>
#endif
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

namespace {
const uint32_t kStateMagic = 0x4C565354; // 'LVST'
const uint32_t kStateVersion = 1;
const uint32_t kExtraMagic = 0x41525458; // 'XTRA': [tag u32][size u32][bytes] after the parameter values

inline void cpuRelax() {
#if defined(ZV_X86_FP)
    _mm_pause();
#elif defined(__aarch64__)
    __asm__ __volatile__("yield");
#endif
}
}

// ---------------------------------------------------------------- audio gate
// Host/GUI threads take a WriteScope for multi-parameter writes (reconfigure = false) or prepare/reset
// (reconfigure = true). One writer at a time. A parameter writer waits 2 s at most and then goes on, which is
// harmless (single values are atomic). prepare/reset replace buffers, so they wait until the block has really ended.
// A call from inside our own process() never waits: it would wait for itself.
namespace {
uintptr_t threadId() { // never 0, no allocation (std::this_thread::get_id() may allocate in threads of the host)
#if defined(_WIN32)
    return (uintptr_t)GetCurrentThreadId();
#else
    return (uintptr_t)pthread_self();
#endif
}
template <class Cond> bool waitWhile(Cond busy, bool forever) {
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; busy(); ++i) {
        if (i < 200) cpuRelax();
        else if (i < 400) std::this_thread::yield();
        else {
            std::this_thread::sleep_for(std::chrono::microseconds(200));
            if (!forever && std::chrono::steady_clock::now() - t0 > std::chrono::seconds(2)) return false;
        }
    }
    return true;
}
}

PluginCore::WriteScope::WriteScope(PluginCore* core, bool reconfigure) : c_(core), reconfig_(reconfigure) {
    const uintptr_t me = threadId();
    if (c_->audioThread_.load(std::memory_order_relaxed) == me) { granted_ = !reconfig_; return; }
    if (c_->writerThread_.load(std::memory_order_relaxed) == me) { // inside another scope of this thread, which did the waiting
        granted_ = !reconfig_ || c_->reconfig_.load(std::memory_order_relaxed);
        return;
    }
    owns_ = waitWhile([this] { return c_->writerLock_.exchange(true, std::memory_order_acquire); }, reconfig_);
    if (!owns_) return;
    c_->writerThread_.store(me, std::memory_order_relaxed);
    (reconfig_ ? c_->reconfig_ : c_->writing_).store(true, std::memory_order_seq_cst);
    waitWhile([this] { return c_->audioActive_.load(std::memory_order_seq_cst); }, reconfig_);
}

PluginCore::WriteScope::~WriteScope() {
    if (!owns_) return;
    (reconfig_ ? c_->reconfig_ : c_->writing_).store(false, std::memory_order_seq_cst);
    c_->writerThread_.store(0, std::memory_order_relaxed);
    c_->writerLock_.store(false, std::memory_order_release);
}

bool PluginCore::audioEnter() {
    // about 0.05-0.15 ms at most; a parameter batch takes a few microseconds
    for (int i = 0; i < 1500; ++i) {
        audioActive_.store(true, std::memory_order_seq_cst);
        const bool rec = reconfig_.load(std::memory_order_seq_cst);
        if (!rec && !writing_.load(std::memory_order_seq_cst)) {
            audioThread_.store(threadId(), std::memory_order_relaxed);
            return true;
        }
        audioActive_.store(false, std::memory_order_seq_cst);
        if (rec) return false;
        cpuRelax();
    }
    // the writer was preempted: single values are atomic, so rendering is safe, just not all-or-nothing
    audioActive_.store(true, std::memory_order_seq_cst);
    if (!reconfig_.load(std::memory_order_seq_cst)) {
        audioThread_.store(threadId(), std::memory_order_relaxed);
        return true;
    }
    audioActive_.store(false, std::memory_order_seq_cst);
    return false;
}

PluginCore::PluginCore(int numParams, const ParamInfo* infos, int numPrograms,
                       const char* const* programNames, const float* programTable)
    : numParams_(numParams), infos_(infos), params_(new std::atomic<float>[numParams]),
      numPrograms_(numPrograms), programNames_(programNames), programTable_(programTable) {
    for (int i = 0; i < numParams_; ++i) params_[i].store(infos_[i].defaultValue);
    if (numPrograms_ > 0 && programTable_) loadProgram(0);
}

PluginCore::~PluginCore() {}

void PluginCore::setParam(int i, float v) {
    if (i < 0 || i >= numParams_) return;
    if (!(v >= 0.f)) v = 0.f; // also catches NaN
    if (v > 1.f) v = 1.f;
    const int steps = infos_[i].stepCount;
    if (steps > 0) v = (float)((int)(v * steps + 0.5f)) / (float)steps;
    params_[i].store(v, std::memory_order_relaxed);
    markDirty();
}

void PluginCore::formatParam(int i, float v, char* buf, size_t n) const {
    (void)i;
    std::snprintf(buf, n, "%.0f", v * 100.0);
}

void PluginCore::displayText(int i, char* buf, size_t n) const {
    char v[48];
    formatParam(i, param(i), v, sizeof v);
    const char* u = infos_[i].unit;
    // only append the unit to numeric values ("80 HZ" but not "EVEN")
    const bool numeric = v[0] && (std::isdigit((unsigned char)v[0]) || v[0] == '-' || v[0] == '+' || v[0] == '.');
    if (u && u[0] && numeric) std::snprintf(buf, n, "%s %s", v, u);
    else std::snprintf(buf, n, "%s", v);
    for (char* c = buf; *c; ++c) *c = (char)std::toupper((unsigned char)*c);
}

void PluginCore::hostText(int i, float v, char* buf, size_t n) const {
    char t[48];
    v = v >= 0.f ? (v <= 1.f ? v : 1.f) : 0.f; // hosts pass anything; plugins index tables with it (NaN -> 0)
    formatParam(i, v, t, sizeof t);
    const char* u = infos_[i].unit;
    const bool numeric = t[0] && (std::isdigit((unsigned char)t[0]) || t[0] == '-' || t[0] == '+' || t[0] == '.');
    if (u && u[0] && numeric) std::snprintf(buf, n, "%s %s", t, u);
    else std::snprintf(buf, n, "%s", t);
}

const char* PluginCore::programName(int p) const {
    if (p < 0 || p >= numPrograms_ || !programNames_) return "";
    return programNames_[p];
}

void PluginCore::loadProgram(int p) {
    if (p < 0 || p >= numPrograms_ || !programTable_) return;
    WriteScope w(this, false);
    program_.store(p, std::memory_order_relaxed);
    for (int i = 0; i < numParams_; ++i)
        if (!presetKeeps(i)) setParam(i, programTable_[p * numParams_ + i]);
}

std::vector<uint8_t> PluginCore::saveState() const {
    std::vector<uint8_t> s(16 + 4 * (size_t)numParams_);
    uint32_t hdr[4] = {kStateMagic, kStateVersion, (uint32_t)numParams_, (uint32_t)program_.load(std::memory_order_relaxed)};
    std::memcpy(s.data(), hdr, 16);
    for (int i = 0; i < numParams_; ++i) {
        const float v = param(i);
        std::memcpy(s.data() + 16 + 4 * i, &v, 4);
    }
    const std::vector<uint8_t> x = extraState();
    if (!x.empty()) {
        const uint32_t h[2] = {kExtraMagic, (uint32_t)x.size()};
        const uint8_t* p = (const uint8_t*)h;
        s.insert(s.end(), p, p + 8);
        s.insert(s.end(), x.begin(), x.end());
    }
    return s;
}

bool PluginCore::loadState(const void* data, size_t size) {
    if (!data || size < 16) return false;
    uint32_t hdr[4];
    std::memcpy(hdr, data, 16);
    if (hdr[0] != kStateMagic) return false;
    const size_t n = hdr[2];
    if (size < 16 + 4 * n) return false;
    // chunks behind the values: [tag u32][size u32][bytes]. Anything unknown is ignored; if ours is cut off, the state is damaged
    const uint8_t* extra = nullptr;
    size_t extraSize = 0;
    for (size_t at = 16 + 4 * n; at < size;) {
        const uint8_t* p = (const uint8_t*)data + at;
        const size_t rest = size - at;
        const bool ours = std::memcmp(p, &kExtraMagic, rest < 4 ? rest : 4) == 0;
        uint32_t len = 0;
        if (rest >= 8) std::memcpy(&len, p + 4, 4);
        if (rest < 8 || len > rest - 8) {
            if (ours) return false;
            break;
        }
        if (ours) { extra = p + 8; extraSize = len; }
        at += 8 + (size_t)len;
    }
    {
        WriteScope w(this, false);
        if ((int)hdr[3] >= 0 && (int)hdr[3] < numPrograms_) program_.store((int)hdr[3], std::memory_order_relaxed);
        // params beyond what was saved keep their defaults -> old sessions load in newer versions
        for (size_t i = 0; i < n && (int)i < numParams_; ++i) {
            float v;
            std::memcpy(&v, (const uint8_t*)data + 16 + 4 * i, 4);
            setParam((int)i, v == v ? v : legacyValue((int)i)); // a damaged value (NaN) falls back to the default
        }
        for (int i = (int)n; i < numParams_; ++i) setParam(i, legacyValue(i));
    }
    setExtraState(extra, extraSize);
    return true;
}

void PluginCore::guiBegin(int i) { if (host) host->beginEdit(i); }
void PluginCore::guiSet(int i, float v) {
    setParam(i, v);
    if (host) host->performEdit(i, param(i));
}
void PluginCore::guiEnd(int i) { if (host) host->endEdit(i); }
void PluginCore::guiProgram(int p) {
    if (p < 0 || p >= numPrograms_) return;
    loadProgram(p);
    for (int i = 0; i < numParams_; ++i) { guiBegin(i); guiSet(i, param(i)); guiEnd(i); }
    if (host) host->updateDisplay();
}

#if defined(ZV_X86_FP)
ScopedFlushDenormals::ScopedFlushDenormals() : old(_mm_getcsr()) { _mm_setcsr((unsigned)old | 0x8040u); }
ScopedFlushDenormals::~ScopedFlushDenormals() { _mm_setcsr((unsigned)old); }
#elif defined(__aarch64__)
ScopedFlushDenormals::ScopedFlushDenormals() {
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(old));
    __asm__ __volatile__("msr fpcr, %0" : : "r"(old | (1ull << 24)));
}
ScopedFlushDenormals::~ScopedFlushDenormals() { __asm__ __volatile__("msr fpcr, %0" : : "r"(old)); }
#else
ScopedFlushDenormals::ScopedFlushDenormals() : old(0) {}
ScopedFlushDenormals::~ScopedFlushDenormals() {}
#endif
