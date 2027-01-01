// Counts operator new / delete on the current thread while a tk::AllocGuard lives (see checks.h).
#include <cstdlib>
#include <new>
#include "checks.h"
#ifdef _WIN32
#include <malloc.h>
#endif

namespace {
struct Counter { int armed; long long n; size_t first; };
thread_local Counter counter = {0, 0, 0};

inline void note(size_t size) {
    Counter& c = counter;
    if (!c.armed) return;
    if (c.n++ == 0) c.first = size;
}
void* grab(size_t size) {
    note(size);
    void* p = std::malloc(size ? size : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void* grabAligned(size_t size, size_t align) {
    note(size);
    if (align < sizeof(void*)) align = sizeof(void*);
    if (!size) size = 1;
#ifdef _WIN32
    void* p = _aligned_malloc(size, align);
#else
    void* p = nullptr;
    if (posix_memalign(&p, align, size) != 0) p = nullptr;
#endif
    if (!p) throw std::bad_alloc();
    return p;
}
void drop(void* p) { if (p) { note(0); std::free(p); } }
void dropAligned(void* p) {
    if (!p) return;
    note(0);
#ifdef _WIN32
    _aligned_free(p);
#else
    std::free(p);
#endif
}
}

void* operator new(size_t n) { return grab(n); }
void* operator new[](size_t n) { return grab(n); }
void* operator new(size_t n, std::align_val_t a) { return grabAligned(n, (size_t)a); }
void* operator new[](size_t n, std::align_val_t a) { return grabAligned(n, (size_t)a); }
void* operator new(size_t n, const std::nothrow_t&) noexcept { note(n); return std::malloc(n ? n : 1); }
void* operator new[](size_t n, const std::nothrow_t&) noexcept { note(n); return std::malloc(n ? n : 1); }
void operator delete(void* p, const std::nothrow_t&) noexcept { drop(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { drop(p); }
void operator delete(void* p) noexcept { drop(p); }
void operator delete[](void* p) noexcept { drop(p); }
void operator delete(void* p, size_t) noexcept { drop(p); }
void operator delete[](void* p, size_t) noexcept { drop(p); }
void operator delete(void* p, std::align_val_t) noexcept { dropAligned(p); }
void operator delete[](void* p, std::align_val_t) noexcept { dropAligned(p); }
void operator delete(void* p, size_t, std::align_val_t) noexcept { dropAligned(p); }
void operator delete[](void* p, size_t, std::align_val_t) noexcept { dropAligned(p); }

namespace tk {
AllocGuard::AllocGuard() { if (counter.armed++ == 0) { counter.n = 0; counter.first = 0; } }
AllocGuard::~AllocGuard() { --counter.armed; }
long long AllocGuard::count() const { return counter.n; }
size_t AllocGuard::firstSize() const { return counter.first; }
}
