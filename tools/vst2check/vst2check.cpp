// Generic VST2 host check: loads a plugin the way a DAW does and exercises it. Windows (.dll) and Linux (.so).
//
//   vst2check <plugin.dll|.so> [dragX dragY] [--no-gui]
//
// dragX dragY = canvas-at-2x window coordinates of a knob to test GUI automation (default: search one).
// Exit code 0 = passed, 1 = failed, 2 = usage. Linux needs a display for the editor part (Xvfb works).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>
#if defined(_WIN32)
#include <windows.h>
#else
#include <X11/Xlib.h>
#include <dlfcn.h>
#endif

struct AEffect;
typedef intptr_t (*audioMasterCallback)(AEffect*, int32_t, int32_t, intptr_t, void*, float);
struct AEffect {
    int32_t magic;
    intptr_t (*dispatcher)(AEffect*, int32_t, int32_t, intptr_t, void*, float);
    void (*process)(AEffect*, float**, float**, int32_t);
    void (*setParameter)(AEffect*, int32_t, float);
    float (*getParameter)(AEffect*, int32_t);
    int32_t numPrograms, numParams, numInputs, numOutputs, flags;
    intptr_t resvd1, resvd2;
    int32_t initialDelay, realQualities, offQualities;
    float ioRatio;
    void* object;
    void* user;
    int32_t uniqueID, version;
    void (*processReplacing)(AEffect*, float**, float**, int32_t);
    void (*processDoubleReplacing)(AEffect*, double**, double**, int32_t);
    char future[56];
};
struct ERect { int16_t top, left, bottom, right; };
struct VstMidiEvent {
    int32_t type, byteSize, deltaFrames, flags, noteLength, noteOffset;
    char midiData[4];
    char detune, noteOffVelocity, reserved1, reserved2;
};
struct VstTimeInfo {
    double samplePos, sampleRate, nanoSeconds, ppqPos, tempo, barStartPos, cycleStartPos, cycleEndPos;
    int32_t timeSigNumerator, timeSigDenominator, smpteOffset, smpteFrameRate, samplesToNextClock, flags;
};
struct EventList { // VstEvents with any number of entries
    std::vector<VstMidiEvent> ev;
    std::vector<char> mem;
    void add(int st, int d1, int d2, int delta) {
        VstMidiEvent e{};
        e.type = 1; e.byteSize = sizeof(VstMidiEvent); e.deltaFrames = delta;
        e.midiData[0] = (char)st; e.midiData[1] = (char)d1; e.midiData[2] = (char)d2;
        ev.push_back(e);
    }
    void* get() {
        mem.assign(2 * sizeof(intptr_t) + (ev.size() + 2) * sizeof(void*), 0);
        *(int32_t*)mem.data() = (int32_t)ev.size();
        for (size_t i = 0; i < ev.size(); ++i) { void* q = &ev[i]; std::memcpy(mem.data() + 2 * sizeof(intptr_t) + i * sizeof(void*), &q, sizeof q); }
        return mem.data();
    }
};

static VstTimeInfo gTime = {};
static int gFailures = 0;
#define CHECK(c, ...) do { if (!(c)) { std::printf("  FAIL: " __VA_ARGS__); std::printf("\n"); ++gFailures; } } while (0)

// ---------------------------------------------------------------- window
#if defined(_WIN32)
typedef HMODULE Lib;
static Lib openLib(const char* p) { return LoadLibraryA(p); }
static void* symbol(Lib l, const char* n) { return (void*)GetProcAddress(l, n); }
static bool guiAvailable() { return true; }
struct Win {
    HWND h;
    Win(int w, int hh) {
        WNDCLASSA wc = {};
        wc.lpfnWndProc = DefWindowProcA;
        wc.hInstance = GetModuleHandleA(nullptr);
        wc.lpszClassName = "Vst2CheckWnd";
        RegisterClassA(&wc);
        h = CreateWindowA("Vst2CheckWnd", "vst2check", WS_POPUP | WS_CLIPCHILDREN, 0, 0, w, hh, nullptr, nullptr, wc.hInstance, nullptr);
        ShowWindow(h, SW_SHOWNOACTIVATE);
    }
    ~Win() { DestroyWindow(h); }
    void* handle() { return h; }
    void resize(int w, int hh) { SetWindowPos(h, nullptr, 0, 0, w, hh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE); }
    bool child(int& w, int& hh) {
        HWND c = GetWindow(h, GW_CHILD);
        RECT r;
        if (!c || !GetClientRect(c, &r)) return false;
        w = r.right; hh = r.bottom;
        return true;
    }
    void mouse(int kind, int x, int y) {
        if (HWND c = GetWindow(h, GW_CHILD))
            SendMessageA(c, kind == 0 ? WM_LBUTTONDOWN : kind == 1 ? WM_MOUSEMOVE : WM_LBUTTONUP, kind == 2 ? 0 : MK_LBUTTON, MAKELPARAM(x, y));
    }
};
static void pumpOnce() { MSG m; while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); } }
#else
typedef void* Lib;
static Lib openLib(const char* p) { return dlopen(std::strchr(p, '/') ? p : (std::string("./") + p).c_str(), RTLD_LAZY | RTLD_LOCAL); }
static void* symbol(Lib l, const char* n) { return dlsym(l, n); }
static Display* gDpy = nullptr;
static bool guiAvailable() { return gDpy || (gDpy = XOpenDisplay(nullptr)) != nullptr; }
struct Win {
    Window h;
    Win(int w, int hh) { h = XCreateSimpleWindow(gDpy, DefaultRootWindow(gDpy), 0, 0, (unsigned)w, (unsigned)hh, 0, 0, 0); XMapWindow(gDpy, h); XSync(gDpy, False); }
    ~Win() { XDestroyWindow(gDpy, h); XSync(gDpy, False); }
    void* handle() { return (void*)(uintptr_t)h; }
    void resize(int w, int hh) { XResizeWindow(gDpy, h, (unsigned)w, (unsigned)hh); XSync(gDpy, False); }
    Window childWin() {
        Window root, parent, *kids = nullptr;
        unsigned n = 0;
        XSync(gDpy, False);
        XQueryTree(gDpy, h, &root, &parent, &kids, &n);
        const Window c = n ? kids[0] : 0;
        if (kids) XFree(kids);
        return c;
    }
    bool child(int& w, int& hh) {
        const Window c = childWin();
        XWindowAttributes a;
        if (!c || !XGetWindowAttributes(gDpy, c, &a)) return false;
        w = a.width; hh = a.height;
        return true;
    }
    void mouse(int kind, int x, int y) {
        const Window c = childWin();
        if (!c) return;
        XEvent e = {};
        e.xany.window = c;
        if (kind == 1) {
            e.type = MotionNotify;
            e.xmotion.x = x; e.xmotion.y = y; e.xmotion.state = Button1Mask; e.xmotion.same_screen = True; e.xmotion.root = DefaultRootWindow(gDpy);
            XSendEvent(gDpy, c, True, PointerMotionMask | ButtonMotionMask | Button1MotionMask, &e);
        } else {
            static Time t = 1000;
            e.type = kind == 0 ? ButtonPress : ButtonRelease;
            e.xbutton.x = x; e.xbutton.y = y; e.xbutton.button = Button1; e.xbutton.same_screen = True; e.xbutton.root = DefaultRootWindow(gDpy);
            e.xbutton.state = kind == 0 ? 0 : Button1Mask;
            e.xbutton.time = t += 500;
            XSendEvent(gDpy, c, True, kind == 0 ? ButtonPressMask : ButtonReleaseMask, &e);
        }
        XSync(gDpy, False);
    }
};
static void pumpOnce() {}
#endif

// ---------------------------------------------------------------- host side
static int gAutomate = 0, gBegin = 0, gEnd = 0, gOffline = 0, gSizeCalls = 0, gIoChanged = 0, gOddTime = 0;
static Win* gWin = nullptr;
static intptr_t hostCb(AEffect*, int32_t op, int32_t idx, intptr_t val, void*, float) {
    switch (op) {
    case 0: ++gAutomate; return 0;
    case 1: return 2400;
    case 7: // playing in a loop, 3/4: position, tempo, bar, loop and time signature are valid
        gTime.tempo = 140.0; gTime.flags = (1 << 1) | (1 << 2) | (1 << 9) | (1 << 10) | (1 << 11) | (1 << 12) | (1 << 13);
        gTime.timeSigNumerator = 3; gTime.timeSigDenominator = 4; gTime.barStartPos = 3 * std::floor(gTime.ppqPos / 3);
        gTime.cycleStartPos = 0; gTime.cycleEndPos = 1e5;
        if (gOddTime) { // nonsense
            static unsigned k = 0;
            static const double odd[] = {NAN, INFINITY, -1e300, -7.3, 0, 2.5, 1e300};
            static const int32_t sig[] = {0, -3, 1, 7, 0x7FFFFFFF};
            ++k;
            gTime.barStartPos = odd[k % 7]; gTime.cycleStartPos = odd[k / 7 % 7]; gTime.cycleEndPos = odd[k / 3 % 7];
            gTime.timeSigNumerator = sig[k % 5]; gTime.timeSigDenominator = sig[k / 5 % 5];
        }
        return (intptr_t)&gTime;
    case 13: ++gIoChanged; return 1;
    case 15: ++gSizeCalls; if (gWin) gWin->resize(idx, (int)val); return 1;
    case 23: return gOffline ? 4 : 2;
    case 43: ++gBegin; return 0;
    case 44: ++gEnd; return 0;
    default: return 0;
    }
}
static AEffect* fx = nullptr;
static intptr_t call(int op, int idx = 0, intptr_t val = 0, void* ptr = nullptr, float opt = 0) { return fx->dispatcher(fx, op, idx, val, ptr, opt); }
static void pump(int ms) {
    const auto t0 = std::chrono::steady_clock::now();
    do {
        pumpOnce();
        call(19); // effEditIdle
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    } while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(ms));
}
static bool finite(const std::vector<float>& x, float lim = 100.f) { for (float v : x) if (!(std::fabs(v) < lim)) return false; return true; }
static double rmsDb(const std::vector<float>& x) { double s = 0; for (float v : x) s += (double)v * v; return 10 * std::log10(s / (double)std::max<size_t>(1, x.size()) + 1e-30); }

int main(int argc, char** argv) {
    const char* path = nullptr;
    int dx = -1, dy = -1;
    bool gui = true;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--no-gui")) gui = false;
        else if (!path) path = argv[i];
        else if (dx < 0) dx = std::atoi(argv[i]);
        else dy = std::atoi(argv[i]);
    }
    if (!path) { std::printf("usage: vst2check plugin.dll|plugin.so [dragX dragY] [--no-gui]\n"); return 2; }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
#if defined(_WIN32) // neither depend on nor touch the user's own GUI settings
    SetEnvironmentVariableA("APPDATA", "Z:\\zvelta-check-no-settings");
#else
    setenv("XDG_CONFIG_HOME", "/nonexistent/zvelta-check", 1);
#endif
    Lib m = openLib(path);
    if (!m) { std::printf("FAIL load %s\n", path); return 1; }
    auto entry = (AEffect * (*)(audioMasterCallback))symbol(m, "VSTPluginMain");
    if (!entry) { std::printf("FAIL no VSTPluginMain\n"); return 1; }
#if !defined(_WIN32)
    {
        auto old = (AEffect * (*)(audioMasterCallback))symbol(m, "main");
        CHECK(old != nullptr, "no \"main\" alias");
        if (old) { AEffect* e = old(hostCb); CHECK(e && e->magic == 0x56737450, "\"main\" alias"); if (e) e->dispatcher(e, 1, 0, 0, nullptr, 0); }
        CHECK(!symbol(m, "_Z16createPluginCorev"), "internal symbols are exported");
    }
#endif
    CHECK(entry(nullptr) == nullptr, "entry without a host callback");
    fx = entry(hostCb);
    if (!fx || fx->magic != 0x56737450) { std::printf("FAIL bad AEffect\n"); return 1; }
    char name[64] = {0};
    call(45, 0, 0, name);
    std::printf("%s: %d params, %d programs, id %08x, latency %d\n", name, fx->numParams, fx->numPrograms, (unsigned)fx->uniqueID, fx->initialDelay);
    for (int i = 0; i < fx->numParams; ++i) {
        char n[64], d[64], l[64];
        std::memset(n, 1, 64); std::memset(d, 1, 64); std::memset(l, 1, 64);
        call(8, i, 0, n); call(7, i, 0, d); call(6, i, 0, l);
        CHECK(std::memchr(n, 0, 24) && std::memchr(d, 0, 24) && std::memchr(l, 0, 8), "parameter %d: text too long", i);
        CHECK(n[24] == 1 && d[24] == 1 && l[8] == 1, "parameter %d: wrote past the text buffer", i);
        d[63] = 0;
        std::printf("  %-12s %s %s\n", n, d, l);
        // typed text -> value -> the same text
        const float v0 = fx->getParameter(fx, i);
        std::string typed = d;
        CHECK(call(27, i, 0, (void*)typed.c_str()) == 1, "%s: text \"%s\" not accepted", n, d);
        CHECK(fx->getParameter(fx, i) == v0, "%s: typing the shown text changed the value", n);
    }
    {
        char t[64] = {0};
        call(7, -1, 0, t); call(7, fx->numParams, 0, t); call(8, 9999, 0, t);
        fx->setParameter(fx, -1, 0.5f); fx->setParameter(fx, fx->numParams, 0.5f);
        fx->getParameter(fx, -1); fx->getParameter(fx, 9999);
        fx->setParameter(fx, 0, NAN);
        CHECK(std::isfinite(fx->getParameter(fx, 0)), "NaN parameter value");
        call(2, 0, 9999); call(2, 0, -5); call(2, 0, 0);
        for (int p = 0; p < fx->numPrograms; ++p) { CHECK(call(29, p, 0, t) == 1 && t[0], "program %d without a name", p); }
    }
    const bool synth = (fx->flags & (1 << 8)) != 0;
    if (synth) {
        CHECK(fx->numInputs == 0, "synth should have 0 inputs (has %d)", fx->numInputs);
        CHECK(call(51, 0, 0, (void*)"receiveVstMidiEvent") == 1, "canDo receiveVstMidiEvent");
        CHECK(call(35) == 2, "category synth");
        std::printf("synth: yes\n");
    }
    const int B = 256;
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> u(0, 1);
    for (double fs : {44100.0, 48000.0, 96000.0}) {
        call(10, 0, 0, nullptr, (float)fs);
        call(11, 0, B);
        call(12, 0, 1);
        std::vector<float> l(B), r(B);
        bool ok = true;
        double energy = 0;
        for (int b = 0; b < (int)(fs * 3 / B); ++b) {
            if (synth) { // chord on every 60 blocks, off 40 blocks later, plus a bend and mod wheel
                EventList ev;
                static const int chord[3] = {40, 47, 52};
                if (b % 60 == 0) for (int k = 0; k < 3; ++k) ev.add(0x90, chord[k], 100, 17 * k);
                if (b % 60 == 40) for (int k = 0; k < 3; ++k) ev.add(0x80, chord[k], 0, 5 * k);
                if (b % 60 == 20) { ev.add(0xE0, 0, 80, 3); ev.add(0xB0, 1, 90, 9); }
                if (b % 60 == 30) { ev.add(0xE0, 0, 64, 0); ev.add(0xB0, 1, 0, 0); }
                if (!ev.ev.empty()) call(25, 0, 0, ev.get());
            }
            if (b % 9 == 0) fx->setParameter(fx, (int)(rng() % (unsigned)fx->numParams), u(rng));
            if (b % 400 == 0 && fx->numPrograms > 1) call(2, 0, (intptr_t)(rng() % (unsigned)fx->numPrograms));
            gOffline = (b / 200) % 2;
            gTime.ppqPos += B / fs * 140 / 60;
            gOddTime = (b / 50) % 4 == 3;
            for (int i = 0; i < B; ++i) l[(size_t)i] = r[(size_t)i] = ((b / 100) % 4 == 3) ? 0.f : (u(rng) * 2 - 1) * 0.8f;
            float* io[2] = {l.data(), r.data()};
            fx->processReplacing(fx, io, io, B); // in-place
            ok = ok && finite(l) && finite(r);
            for (float v : l) energy += (double)v * v;
        }
        CHECK(ok, "bad output at fs=%.0f", fs);
        if (synth) {
            const double db = 10 * std::log10(energy / (fs * 3) + 1e-20);
            std::printf("fs=%.0f: synth output rms %.1f dB\n", fs, db);
            CHECK(db > -60, "synth produced no sound at fs=%.0f", fs);
        }
        std::printf("fs=%.0f: process ok=%d latency=%d\n", fs, (int)ok, fx->initialDelay);
        call(12, 0, 0);
    }
    gOffline = gOddTime = 0;
    call(2, 0, 0);
    call(10, 0, 0, nullptr, 48000.f);
    call(11, 0, 128);
    call(12, 0, 1);
    { // odd blocks: 0, 1, longer than announced; missing channels
        for (int n : {0, 1, 3, 127, 128, 129, 1024, 5000, 1}) {
            std::vector<float> a((size_t)n + 64, 7.f), b = a, x = a, y = a;
            for (int i = 0; i < n; ++i) a[(size_t)i + 32] = b[(size_t)i + 32] = u(rng) * 0.5f;
            float *in[2] = {a.data() + 32, b.data() + 32}, *out[2] = {x.data() + 32, y.data() + 32}, *none[2] = {nullptr, nullptr}, *half[2] = {out[0], nullptr};
            fx->processReplacing(fx, in, out, n);
            bool guard = true;
            for (int i = 0; i < 32; ++i) guard = guard && x[(size_t)i] == 7.f && x[(size_t)(n + 32 + i)] == 7.f && y[(size_t)i] == 7.f && y[(size_t)(n + 32 + i)] == 7.f;
            CHECK(guard, "block of %d: wrote outside the buffer", n);
            CHECK(finite(x) && finite(y), "block of %d: bad output", n);
            fx->processReplacing(fx, none, out, n);
            fx->processReplacing(fx, in, half, n);
            fx->processReplacing(fx, in, none, n);
            CHECK(finite(x), "missing channels");
        }
    }
    if (synth) {
        const int N = 512;
        std::vector<float> L(N), R(N);
        float* out[2] = {L.data(), R.data()};
        auto run = [&](double sec) { std::vector<float> all; for (int k = 0; k < (int)(sec * 48000 / N); ++k) { fx->processReplacing(fx, nullptr, out, N); all.insert(all.end(), L.begin(), L.end()); } CHECK(finite(all), "bad output"); return all; };
        const int kill = 120;
        auto silence = [&] { EventList e; e.add(0xB0, kill, 0, 0); call(25, 0, 0, e.get()); run(0.5); };
        silence();
        { // events queued before a stop must not play after the restart
            EventList e;
            e.add(0x90, 45, 110, 0);
            call(25, 0, 0, e.get());
            call(12, 0, 0);
            call(12, 0, 1);
            const double d = rmsDb(run(0.5));
            CHECK(d < -70, "a note queued before a stop sounds after the restart (%.1f dB)", d);
        }
        { // many events in one block; the note-offs at the end must all arrive
            EventList e;
            for (int k = 0; k < 6000; ++k) e.add(0x90, 36 + k % 60, 80, k % 200);
            for (int k = 0; k < 6000; ++k) e.add(0x80, 36 + k % 60, 0, 200 + k % 300);
            call(25, 0, 0, e.get());
            run(1);
            std::vector<float> all = run(24);
            const double d = rmsDb(std::vector<float>(all.end() - 12000, all.end()));
            CHECK(d < -60, "event flood: notes hang (%.1f dB)", d);
        }
        { // note-off later than the block: played at its end. The pause is for instruments that render in the background: the
          // flood above asked for every key
            std::this_thread::sleep_for(std::chrono::milliseconds(2000));
            EventList e, o;
            e.add(0x90, 45, 110, 0);
            call(25, 0, 0, e.get());
            const double on = rmsDb(run(0.8));
            o.add(0x80, 45, 0, 100000);
            call(25, 0, 0, o.get());
            std::vector<float> all = run(24);
            const double d = rmsDb(std::vector<float>(all.end() - 12000, all.end()));
            CHECK(on > -70 && d < on - 40, "late note-off: %.1f dB, then %.1f dB", on, d);
        }
    } else { // host bypass: exact, delayed by the latency
        CHECK(call(51, 0, 0, (void*)"bypass") == 1 && call(44, 0, 1) == 1, "bypass not supported");
        const size_t lat = (size_t)fx->initialDelay, N = 24000 + 3 * lat;
        std::vector<float> in(N), out(N);
        for (float& v : in) v = u(rng) - 0.5f;
        std::vector<float> inC = in, outR(N);
        for (size_t k = 0; k + 480 <= N; k += 480) {
            float *i[2] = {inC.data() + k, inC.data() + k}, *o[2] = {out.data() + k, outR.data() + k};
            fx->processReplacing(fx, i, o, 480);
        }
        size_t bad = 0;
        for (size_t k = 2000 + 2 * lat; k + 480 < N; ++k) bad += out[k] != in[k - lat];
        CHECK(bad == 0, "bypassed output differs from the delayed input in %d samples", (int)bad);
        call(44, 0, 0);
    }
    call(12, 0, 0);

    ERect* r = nullptr;
    if ((fx->flags & 1) && call(13, 0, 0, &r) && r && !(gui && guiAvailable())) std::printf("editor: SKIPPED (no display)\n");
    else if (fx->flags & 1) {
        CHECK(r != nullptr, "effEditGetRect");
        const int W = r ? r->right - r->left : 0, H = r ? r->bottom - r->top : 0;
        CHECK(W >= 400 && H >= 270, "editor size %dx%d", W, H);
        Win top(W, H);
        gWin = &top;
        CHECK(call(14, 0, 0, nullptr) == 0, "editor opened without a parent");
        int cw = 0, ch = 0;
        for (int pass = 0; pass < 10; ++pass) {
            CHECK(call(14, 0, 0, top.handle()) == 1, "editor open");
            pump(pass ? 40 : 200);
            CHECK(top.child(cw, ch) && cw == W && ch == H, "editor child window %dx%d, rect %dx%d", cw, ch, W, H);
            if (pass == 0) {
                std::vector<float> before((size_t)fx->numParams);
                for (int i = 0; i < fx->numParams; ++i) before[(size_t)i] = fx->getParameter(fx, i);
                const int a0 = gAutomate;
                const float sc = (float)W / 800.f;
                int changed = -1;
                auto drag = [&](int x, int y, int by) { // true if a parameter moved
                    x = (int)(x * sc); y = (int)(y * sc); by = (int)(by * sc);
                    top.mouse(0, x, y); top.mouse(1, x, y + by / 2); top.mouse(1, x, y + by); top.mouse(2, x, y + by);
                    pump(20);
                    for (int i = 0; i < fx->numParams; ++i) if (fx->getParameter(fx, i) != before[(size_t)i]) changed = i;
                    return changed >= 0;
                };
                bool hit = dx >= 0 && dy >= 0 && (drag(dx, dy, -60) || drag(dx, dy, 60));
                for (int y : {364, 296, 430, 284, 418, 340, 390, 320, 260, 450}) // knob rows of the common layouts
                    for (int x = 100; !hit && x <= 700; x += 40) hit = drag(x, y, -60) || drag(x, y, 60);
                std::printf("gui drag: param %d changed, automate msgs %d, begin/end %d/%d\n", changed, gAutomate - a0, gBegin, gEnd);
                CHECK(hit && gAutomate > a0 && gBegin == gEnd && gBegin > 0, "gui drag automation");
            }
            call(15);
            CHECK(!top.child(cw, ch), "editor child not destroyed");
        }
        call(14, 0, 0, top.handle()); // left open on purpose: effClose has to clean up
        pump(30);
        std::printf("editor %dx%d open/close x10 ok\n", W, H);
        call(1);
        fx = nullptr;
        CHECK(!top.child(cw, ch), "effClose left the editor window behind");
        gWin = nullptr;
    }
    if (fx) call(1);
    std::printf("vst2check %s: %s\n", name, gFailures ? "FAIL" : "PASS");
    return gFailures ? 1 : 0;
}
