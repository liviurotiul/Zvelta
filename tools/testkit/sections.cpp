// testkit: sections, sharding, machine-readable results, CPU timer and the machine-wide benchmark lock.
#include "testkit.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#if defined(__x86_64__) || defined(_M_X64)
#include <intrin.h>
#define TK_HAS_TSC 1
#endif
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#endif

namespace tk {

int failures = 0;
long long checks = 0;

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

namespace {

struct Sec { std::string name; int items, flags; bool ran; };

struct State {
    bool ready = false, list = false;
    std::vector<std::string> only;
    int shard = 0, shards = 1;       // shard is 0-based inside
    std::vector<Sec> seen;
    int cur = -1;                    // running section, -1 = none
    bool split = false;              // the running section is shared between processes
    int whole = 0;                   // WholeItems alive
    BenchLock* lock = nullptr;
    long long checks0 = 0;
    int failures0 = 0;
    double t0 = 0, start = now();
};
State& st() { static State s; return s; }

[[noreturn]] void usage(const char* msg) {
    std::printf("testkit: %s\n", msg);
    std::fflush(stdout);
    std::exit(2);
}

void setOnly(const char* v) {
    State& s = st();
    std::string cur;
    for (const char* p = v;; ++p) {
        if (*p == ',' || !*p) { if (!cur.empty()) s.only.push_back(cur); cur.clear(); if (!*p) break; }
        else cur += *p;
    }
}
void setShard(const char* v) {
    int i = 0, n = 0;
    char tail = 0;
    if (std::sscanf(v, "%d/%d%c", &i, &n, &tail) != 2 || n < 1 || i < 1 || i > n) usage("--shard wants i/n with 1 <= i <= n");
    st().shard = i - 1; st().shards = n;
}
void readEnv() {
    State& s = st();
    if (s.ready) return;
    s.ready = true;
    if (const char* v = std::getenv("TK_ONLY")) setOnly(v);
    if (const char* v = std::getenv("TK_SHARD")) setShard(v);
    if (const char* v = std::getenv("TK_LIST")) s.list = *v && *v != '0';
}
bool isNumber(const char* v) {
    if (!*v) return false;
    for (; *v; ++v) if (*v < '0' || *v > '9') return false;
    return true;
}

void endSection() {
    State& s = st();
    if (s.cur < 0) return;
    const Sec& sec = s.seen[(size_t)s.cur];
    std::printf("@tk {\"type\":\"section\",\"name\":\"%s\",\"shard\":%d,\"shards\":%d,\"checks\":%lld,\"failures\":%d,\"seconds\":%.2f}\n",
                sec.name.c_str(), s.split ? s.shard + 1 : 1, s.split ? s.shards : 1, checks - s.checks0, failures - s.failures0, now() - s.t0);
    std::fflush(stdout);
    delete s.lock;
    s.lock = nullptr;
    s.cur = -1;
    s.split = false;
}

// A crash must not open a dialog (the test would hang), and what was printed before it is worth having.
#ifdef _WIN32
LONG WINAPI onCrash(EXCEPTION_POINTERS* e) {
    std::printf("\ntestkit: crashed (exception 0x%08lx)\n", e->ExceptionRecord->ExceptionCode);
    std::fflush(stdout);
    return EXCEPTION_EXECUTE_HANDLER;
}
struct CrashSetup {
    CrashSetup() {
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
        SetUnhandledExceptionFilter(onCrash);
    }
} crashSetup;
#else
void onCrash(int sig) {
    std::printf("\ntestkit: crashed (signal %d)\n", sig);
    std::fflush(stdout);
    raise(sig);   // SA_RESETHAND: the default action now
}
struct CrashSetup {
    CrashSetup() {
#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)   // (they report crashes better)
        struct sigaction a {};
        a.sa_handler = onCrash;
        a.sa_flags = SA_RESETHAND | SA_NODEFER;
        for (int s : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT}) sigaction(s, &a, nullptr);
#endif
    }
} crashSetup;
#endif

} // namespace

void init(int argc, char** argv) {
    readEnv();
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--list")) st().list = true;
        else if (!std::strcmp(argv[i], "--shard") && i + 1 < argc) setShard(argv[++i]);
        // (a plain number is left to the test: Hellforge's "--demos --only 12")
        else if (!std::strcmp(argv[i], "--only") && i + 1 < argc && !isNumber(argv[i + 1])) setOnly(argv[++i]);
    }
}

bool detail::enterSection(const char* name, int items, int flags, const char* marker) {
    readEnv();
    State& s = st();
    endSection();
    if (!marker || !name || !*name) usage("section without a name");
    for (const char* p = name; *p; ++p)
        if (!std::strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-", *p)) usage("section names: letters, digits, _ . -");
    int idx = -1;
    for (size_t i = 0; i < s.seen.size(); ++i) if (s.seen[i].name == name) idx = (int)i;
    if (idx < 0) {
        idx = (int)s.seen.size();
        s.seen.push_back({name, items < 1 ? 1 : items, flags, false});
    } else if (!s.list && s.seen[(size_t)idx].items != (items < 1 ? 1 : items)) usage("the same section with different item counts");
    if (s.list) return false;
    if (!s.only.empty()) {
        bool hit = false;
        for (const auto& o : s.only) hit = hit || o == name;
        if (!hit) return false;
    }
    Sec& sec = s.seen[(size_t)idx];
    // a section without items is one unit: with plain --shard i/n the units are dealt out in turn
    if (sec.items <= 1 && idx % s.shards != s.shard) return false;
    sec.ran = true;
    s.cur = idx;
    s.split = sec.items > 1 && s.shards > 1;
    if (flags & Exclusive) s.lock = new BenchLock;
    s.checks0 = checks; s.failures0 = failures; s.t0 = now();
    return true;
}

bool mine(int item) {
    const State& s = st();
    if (s.whole) return true;
    if (s.cur >= 0 && s.seen[(size_t)s.cur].items <= 1 && s.shards > 1) usage("tk::mine() in a section that declares no items");
    return !s.split || (item % s.shards + s.shards) % s.shards == s.shard;
}
bool once() { return st().whole || !st().split || st().shard == 0; }
WholeItems::WholeItems() { ++st().whole; }
WholeItems::~WholeItems() { --st().whole; }

void tallySum(const char* what, double value, double maxTotal) {
    const State& s = st();
    if (!s.split || s.whole) { TK_CHECK(value <= maxTotal, "%s: %.6g in total, limit %.6g", what, value, maxTotal); return; }
    std::printf("@tk {\"type\":\"tally\",\"section\":\"%s\",\"kind\":\"sum\",\"what\":\"%s\",\"value\":%.17g,\"limit\":%.17g}\n",
                s.seen[(size_t)s.cur].name.c_str(), what, value, maxTotal);
    std::fflush(stdout);
}
void tallySpread(const char* what, double lo, double hi, double maxSpread) {
    const State& s = st();
    if (!s.split || s.whole) { TK_CHECK(!(hi - lo > maxSpread), "%s: spread %.6g (%.6g .. %.6g), limit %.6g", what, hi - lo, lo, hi, maxSpread); return; }
    const bool any = lo <= hi;
    std::printf("@tk {\"type\":\"tally\",\"section\":\"%s\",\"kind\":\"spread\",\"what\":\"%s\",\"any\":%s,\"lo\":%.17g,\"hi\":%.17g,\"limit\":%.17g}\n",
                s.seen[(size_t)s.cur].name.c_str(), what, any ? "true" : "false", any ? lo : 0.0, any ? hi : 0.0, maxSpread);
    std::fflush(stdout);
}

int finish(const char* name) {
    readEnv();
    State& s = st();
    endSection();
    if (s.list) {
        for (const Sec& x : s.seen)
            std::printf("@tk {\"type\":\"list\",\"name\":\"%s\",\"items\":%d,\"exclusive\":%s}\n", x.name.c_str(), x.items, x.flags & Exclusive ? "true" : "false");
        std::fflush(stdout);
        return 0;
    }
    int unknown = 0;
    for (const auto& o : s.only) {
        bool hit = false;
        for (const Sec& x : s.seen) hit = hit || x.name == o;
        if (!hit) { std::printf("testkit: there is no section '%s'\n", o.c_str()); ++unknown; }
    }
    std::printf("%s: %s\n", name, failures || unknown ? "FAIL" : "PASS");
    std::string safe;
    for (const char* p = name; *p; ++p) if (*p != '"' && *p != '\\' && (unsigned char)*p >= 32) safe += *p;
    int ran = 0;
    for (const Sec& x : s.seen) ran += x.ran;
    std::printf("@tk {\"type\":\"result\",\"name\":\"%s\",\"sections\":%d,\"checks\":%lld,\"failures\":%d,\"seconds\":%.2f}\n", safe.c_str(), ran, checks, failures,
                now() - s.start);
    std::fflush(stdout);
    return unknown ? 2 : failures ? 1 : 0;
}

// ---------------------------------------------------------------- CPU timer
#ifdef _WIN32
void CpuTimer::start() {
    wall_ = now();
#ifdef TK_HAS_TSC
    ULONG64 c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    cyc_ = c;
    tsc_ = __rdtsc();
#endif
}
double CpuTimer::seconds() const {
    const double wall = now() - wall_;
#ifdef TK_HAS_TSC
    // cycles this thread was charged, on the scale of the (constant rate) time stamp counter
    const unsigned long long t = __rdtsc();
    ULONG64 c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    if (t > tsc_ && c > cyc_) return std::min(wall, wall * (double)(c - cyc_) / (double)(t - tsc_));
#endif
    return wall;
}
#else
static double threadCpuNow() {
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return (double)ts.tv_sec + 1e-9 * (double)ts.tv_nsec;
}
void CpuTimer::start() { wall_ = threadCpuNow(); }
double CpuTimer::seconds() const { return threadCpuNow() - wall_; }
#endif

// ---------------------------------------------------------------- benchmark lock
namespace {
int lockDepth = 0;
#ifdef _WIN32
HANDLE lockHandle = nullptr;
int oldPrio = THREAD_PRIORITY_NORMAL;
void lockMachine() {
    lockHandle = CreateMutexA(nullptr, FALSE, "Global\\ZveltaTestBench");
    if (!lockHandle) lockHandle = CreateMutexA(nullptr, FALSE, "Local\\ZveltaTestBench");
    if (lockHandle) WaitForSingleObject(lockHandle, INFINITE);   // (abandoned = its owner crashed: ours now)
    oldPrio = GetThreadPriority(GetCurrentThread());
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
}
void unlockMachine() {
    SetThreadPriority(GetCurrentThread(), oldPrio);
    if (lockHandle) { ReleaseMutex(lockHandle); CloseHandle(lockHandle); lockHandle = nullptr; }
}
#else
int lockFd = -1;
void lockMachine() {
    const mode_t old = umask(0);
    lockFd = open("/tmp/zvelta-test-bench.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0666);
    umask(old);
    if (lockFd >= 0) while (flock(lockFd, LOCK_EX) != 0) {}
}
void unlockMachine() {
    if (lockFd >= 0) { flock(lockFd, LOCK_UN); close(lockFd); lockFd = -1; }
}
#endif
}
BenchLock::BenchLock() { if (lockDepth++ == 0) lockMachine(); }
BenchLock::~BenchLock() { if (--lockDepth == 0) unlockMachine(); }

} // namespace tk
