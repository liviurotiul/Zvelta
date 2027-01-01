// Generic VST3 host check: loads a built plugin the way a DAW does and exercises what DAWs do to it.
// Windows and Linux, written against third_party/pluginterfaces only.
//
//   vst3check <plugin.vst3 (bundle or binary)> [-s section,section...] [--no-gui] [--seconds N]
//
// Sections: factory params state blocks rates buffers automation midi bypass silence gui instances threads cpu
// Exit code 0 = everything passed, 1 = something failed, 2 = usage. Linux needs a display for `gui` (Xvfb works).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <X11/Xlib.h>
#include <dlfcn.h>
#include <poll.h>
#include <unistd.h>
#undef None
#undef Bool
#undef Status
#undef Success
#endif

#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/vstspeaker.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

static std::atomic<int> gFailures{0}, gChecks{0};
#define CHECK(c, ...) do { ++gChecks; if (!(c)) { std::printf("  FAIL: " __VA_ARGS__); std::printf("\n"); ++gFailures; } } while (0)
static bool sameIID(const void* a, const TUID b) { return FUnknownPrivate::iidEqual(a, b); }
static double nowS() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// ---------------------------------------------------------------- host objects
struct HostObj { // counts references so leaks show up
    std::atomic<int> refs{1};
    virtual ~HostObj() {}
};
#define HOST_REFS uint32 PLUGIN_API addRef() override { return (uint32)++refs; } \
                  uint32 PLUGIN_API release() override { return (uint32)--refs; } // owned by the test, never deleted

struct Stream : IBStream, HostObj {
    std::vector<uint8_t> d;
    size_t pos = 0;
    bool failAtEnd = false;    // report the last piece together with an error (some hosts do)
    bool noCount = false;      // do not report the number of bytes written
    HOST_REFS
    tresult PLUGIN_API queryInterface(const TUID iid, void** o) override {
        if (sameIID(iid, FUnknown_iid) || sameIID(iid, IBStream_iid)) { addRef(); *o = this; return kResultOk; }
        *o = nullptr;
        return kNoInterface;
    }
    tresult PLUGIN_API read(void* b, int32 n, int32* got) override {
        const int32 k = (int32)std::min<size_t>((size_t)std::max(0, n), d.size() - pos);
        if (k > 0) std::memcpy(b, d.data() + pos, (size_t)k);
        pos += (size_t)k;
        if (got) *got = k;
        return failAtEnd && k < n ? kResultFalse : kResultOk;
    }
    tresult PLUGIN_API write(void* b, int32 n, int32* w) override {
        d.insert(d.end(), (uint8_t*)b, (uint8_t*)b + n);
        pos = d.size();
        if (w && !noCount) *w = n;
        return kResultOk;
    }
    tresult PLUGIN_API seek(int64 p, int32 m, int64* r) override {
        const int64 base = m == kIBSeekCur ? (int64)pos : m == kIBSeekEnd ? (int64)d.size() : 0;
        pos = (size_t)std::min<int64>((int64)d.size(), std::max<int64>(0, base + p));
        if (r) *r = (int64)pos;
        return kResultOk;
    }
    tresult PLUGIN_API tell(int64* p) override { *p = (int64)pos; return kResultOk; }
};

struct Queue : IParamValueQueue, HostObj {
    ParamID id = 0;
    std::vector<std::pair<int32, double>> pts;
    HOST_REFS
    tresult PLUGIN_API queryInterface(const TUID, void** o) override { *o = nullptr; return kNoInterface; }
    ParamID PLUGIN_API getParameterId() override { return id; }
    int32 PLUGIN_API getPointCount() override { return (int32)pts.size(); }
    tresult PLUGIN_API getPoint(int32 i, int32& off, ParamValue& v) override {
        if (i < 0 || i >= (int32)pts.size()) return kInvalidArgument;
        off = pts[(size_t)i].first;
        v = pts[(size_t)i].second;
        return kResultOk;
    }
    tresult PLUGIN_API addPoint(int32 off, ParamValue v, int32& i) override { pts.push_back({off, v}); i = (int32)pts.size() - 1; return kResultOk; }
};
struct Changes : IParameterChanges, HostObj {
    std::vector<std::unique_ptr<Queue>> q;
    HOST_REFS
    tresult PLUGIN_API queryInterface(const TUID, void** o) override { *o = nullptr; return kNoInterface; }
    int32 PLUGIN_API getParameterCount() override { return (int32)q.size(); }
    IParamValueQueue* PLUGIN_API getParameterData(int32 i) override { return i >= 0 && i < (int32)q.size() ? q[(size_t)i].get() : nullptr; }
    IParamValueQueue* PLUGIN_API addParameterData(const ParamID& id, int32& i) override {
        i = (int32)q.size();
        return &add(id);
    }
    Queue& add(ParamID id) { q.emplace_back(new Queue()); q.back()->id = id; return *q.back(); }
    void set(ParamID id, int32 off, double v) {
        for (auto& x : q) if (x->id == id) { x->pts.push_back({off, v}); return; }
        add(id).pts.push_back({off, v});
    }
};
struct Events : IEventList, HostObj {
    std::vector<Event> e;
    HOST_REFS
    tresult PLUGIN_API queryInterface(const TUID, void** o) override { *o = nullptr; return kNoInterface; }
    int32 PLUGIN_API getEventCount() override { return (int32)e.size(); }
    tresult PLUGIN_API getEvent(int32 i, Event& x) override { if (i < 0 || i >= (int32)e.size()) return kInvalidArgument; x = e[(size_t)i]; return kResultOk; }
    tresult PLUGIN_API addEvent(Event& x) override { e.push_back(x); return kResultOk; }
    void on(int off, int pitch, float vel, int32 id = -1, int ch = 0) {
        Event x{};
        x.sampleOffset = off; x.type = Event::kNoteOnEvent;
        x.noteOn.channel = (int16)ch; x.noteOn.pitch = (int16)pitch; x.noteOn.velocity = vel; x.noteOn.noteId = id;
        e.push_back(x);
    }
    void off(int offs, int pitch, int32 id = -1, int ch = 0) {
        Event x{};
        x.sampleOffset = offs; x.type = Event::kNoteOffEvent;
        x.noteOff.channel = (int16)ch; x.noteOff.pitch = (int16)pitch; x.noteOff.noteId = id;
        e.push_back(x);
    }
};
struct Handler : IComponentHandler, HostObj {
    std::atomic<int> begins{0}, edits{0}, ends{0}, restarts{0};
    std::atomic<int> illegal{0};              // restartComponent while the host is inside a setup/process call
    std::atomic<bool> inCall{false};
    std::thread::id ui = std::this_thread::get_id();
    HOST_REFS
    tresult PLUGIN_API queryInterface(const TUID iid, void** o) override {
        if (sameIID(iid, FUnknown_iid) || sameIID(iid, IComponentHandler_iid)) { addRef(); *o = this; return kResultOk; }
        *o = nullptr;
        return kNoInterface;
    }
    tresult PLUGIN_API beginEdit(ParamID) override { ++begins; return kResultOk; }
    tresult PLUGIN_API performEdit(ParamID, ParamValue) override { ++edits; return kResultOk; }
    tresult PLUGIN_API endEdit(ParamID) override { ++ends; return kResultOk; }
    tresult PLUGIN_API restartComponent(int32) override {
        ++restarts;
        if (inCall || std::this_thread::get_id() != ui) ++illegal;
        return kResultOk;
    }
};

// window + run loop
#if defined(_WIN32)
struct HostWin {
    HWND h = nullptr;
    HostWin(int w, int hh) {
        WNDCLASSA wc = {};
        wc.lpfnWndProc = DefWindowProcA;
        wc.hInstance = GetModuleHandleA(nullptr);
        wc.lpszClassName = "Vst3CheckWnd";
        RegisterClassA(&wc);
        h = CreateWindowA("Vst3CheckWnd", "vst3check", WS_POPUP | WS_CLIPCHILDREN, 0, 0, w, hh, nullptr, nullptr, wc.hInstance, nullptr);
        ShowWindow(h, SW_SHOWNOACTIVATE);
    }
    ~HostWin() { DestroyWindow(h); }
    void* handle() { return h; }
    void resize(int w, int hh) { SetWindowPos(h, nullptr, 0, 0, w, hh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE); }
    bool child(int& w, int& hh) {
        HWND c = GetWindow(h, GW_CHILD);
        if (!c) return false;
        RECT r;
        GetClientRect(c, &r);
        w = r.right; hh = r.bottom;
        return true;
    }
    void mouse(int kind, int x, int y) { // 0 down, 1 move, 2 up
        HWND c = GetWindow(h, GW_CHILD);
        if (!c) return;
        SendMessageA(c, kind == 0 ? WM_LBUTTONDOWN : kind == 1 ? WM_MOUSEMOVE : WM_LBUTTONUP, kind == 2 ? 0 : MK_LBUTTON, MAKELPARAM(x, y));
    }
};
struct Loop {
    void run(double seconds) {
        const double t0 = nowS();
        do {
            MSG m;
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            Sleep(2);
        } while (nowS() - t0 < seconds);
    }
    int registered() const { return 0; }
    int refCount() const { return 1; }
    bool provide(const TUID, void**) { return false; }
};
static bool guiAvailable() { return true; }
#else
static Display* gDpy = nullptr;
static bool guiAvailable() {
    if (!gDpy) gDpy = XOpenDisplay(nullptr);
    return gDpy != nullptr;
}
struct HostWin {
    ::Window h;
    HostWin(int w, int hh) {
        h = XCreateSimpleWindow(gDpy, DefaultRootWindow(gDpy), 0, 0, (unsigned)w, (unsigned)hh, 0, 0, 0);
        XMapWindow(gDpy, h);
        XSync(gDpy, False);
    }
    ~HostWin() { XDestroyWindow(gDpy, h); XSync(gDpy, False); }
    void* handle() { return (void*)(uintptr_t)h; }
    void resize(int w, int hh) { XResizeWindow(gDpy, h, (unsigned)w, (unsigned)hh); XSync(gDpy, False); }
    ::Window childWin() {
        ::Window root, parent, *kids = nullptr;
        unsigned n = 0;
        XSync(gDpy, False);
        XQueryTree(gDpy, h, &root, &parent, &kids, &n);
        const ::Window c = n ? kids[0] : 0;
        if (kids) XFree(kids);
        return c;
    }
    bool child(int& w, int& hh) {
        const ::Window c = childWin();
        if (!c) return false;
        XWindowAttributes a;
        XGetWindowAttributes(gDpy, c, &a);
        w = a.width; hh = a.height;
        return true;
    }
    void mouse(int kind, int x, int y) {
        const ::Window c = childWin();
        if (!c) return;
        XEvent e = {};
        e.xany.window = c;
        if (kind == 1) {
            e.type = MotionNotify;
            e.xmotion.x = x; e.xmotion.y = y; e.xmotion.state = Button1Mask; e.xmotion.same_screen = True;
            e.xmotion.root = DefaultRootWindow(gDpy);
            XSendEvent(gDpy, c, True, PointerMotionMask | ButtonMotionMask | Button1MotionMask, &e);
        } else {
            e.type = kind == 0 ? ButtonPress : ButtonRelease;
            e.xbutton.x = x; e.xbutton.y = y; e.xbutton.button = Button1; e.xbutton.same_screen = True;
            e.xbutton.state = kind == 0 ? 0 : Button1Mask;
            e.xbutton.root = DefaultRootWindow(gDpy);
            e.xbutton.time = (Time)(nowS() * 1000);
            XSendEvent(gDpy, c, True, kind == 0 ? ButtonPressMask : ButtonReleaseMask, &e);
        }
        XSync(gDpy, False);
    }
};
struct Loop : Linux::IRunLoop, HostObj {
    struct Ev { Linux::IEventHandler* h; int fd; };
    struct Tm { Linux::ITimerHandler* h; double every, next; };
    std::vector<Ev> ev;
    std::vector<Tm> tm;
    HOST_REFS
    tresult PLUGIN_API queryInterface(const TUID iid, void** o) override {
        if (sameIID(iid, FUnknown_iid) || sameIID(iid, Linux::IRunLoop_iid)) { addRef(); *o = this; return kResultOk; }
        *o = nullptr;
        return kNoInterface;
    }
    tresult PLUGIN_API registerEventHandler(Linux::IEventHandler* h, Linux::FileDescriptor fd) override { h->addRef(); ev.push_back({h, fd}); return kResultOk; }
    tresult PLUGIN_API unregisterEventHandler(Linux::IEventHandler* h) override {
        for (size_t i = 0; i < ev.size(); ++i) if (ev[i].h == h) { ev.erase(ev.begin() + (long)i); h->release(); return kResultOk; }
        return kResultFalse;
    }
    tresult PLUGIN_API registerTimer(Linux::ITimerHandler* h, Linux::TimerInterval ms) override { h->addRef(); tm.push_back({h, (double)ms * 1e-3, nowS()}); return kResultOk; }
    tresult PLUGIN_API unregisterTimer(Linux::ITimerHandler* h) override {
        for (size_t i = 0; i < tm.size(); ++i) if (tm[i].h == h) { tm.erase(tm.begin() + (long)i); h->release(); return kResultOk; }
        return kResultFalse;
    }
    void run(double seconds) {
        const double t0 = nowS();
        do {
            std::vector<pollfd> p;
            for (auto& e : ev) p.push_back({e.fd, POLLIN, 0});
            poll(p.data(), (nfds_t)p.size(), 3);
            for (size_t i = 0; i < p.size(); ++i)
                if (p[i].revents & POLLIN)
                    for (size_t k = 0; k < ev.size(); ++k) if (ev[k].fd == p[i].fd) { ev[k].h->onFDIsSet(p[i].fd); break; }
            const double t = nowS();
            for (size_t i = 0; i < tm.size(); ++i) if (t >= tm[i].next) { tm[i].next = t + tm[i].every; tm[i].h->onTimer(); }
        } while (nowS() - t0 < seconds);
    }
    int registered() const { return (int)(ev.size() + tm.size()); }
    int refCount() const { return refs; }
    bool provide(const TUID iid, void** o) { return queryInterface(iid, o) == kResultOk; }
};
#endif

struct Frame : IPlugFrame, HostObj {
    HostWin* win = nullptr;
    Loop* loop = nullptr;
    bool callOnSize = true, refuse = false;
    int resizes = 0;
    HOST_REFS
    tresult PLUGIN_API queryInterface(const TUID iid, void** o) override {
        if (sameIID(iid, FUnknown_iid) || sameIID(iid, IPlugFrame_iid)) { addRef(); *o = this; return kResultOk; }
        if (loop && loop->provide(iid, o)) return kResultOk;
        *o = nullptr;
        return kNoInterface;
    }
    tresult PLUGIN_API resizeView(IPlugView* v, ViewRect* r) override {
        ++resizes;
        if (refuse) return kResultFalse;
        win->resize(r->getWidth(), r->getHeight());
        if (callOnSize) v->onSize(r);
        return kResultOk;
    }
};

// ---------------------------------------------------------------- module
struct Module {
    IPluginFactory* f = nullptr;
    TUID cid;
    std::string name, sub;
#if defined(_WIN32)
    HMODULE m = nullptr;
    void* sym(const char* n) { return (void*)GetProcAddress(m, n); }
#else
    void* m = nullptr;
    void* sym(const char* n) { return dlsym(m, n); }
#endif
    static bool exists(const std::string& p) { FILE* x = std::fopen(p.c_str(), "rb"); if (x) std::fclose(x); return x != nullptr; }
    bool load(std::string path) {
        while (!path.empty() && (path.back() == '/' || path.back() == '\\')) path.pop_back();
        const size_t s = path.find_last_of("/\\");
        const std::string base = s == std::string::npos ? path : path.substr(s + 1), stem = base.substr(0, base.rfind('.'));
#if defined(_WIN32)
        const std::string inner = path + "/Contents/x86_64-win/" + stem + ".vst3";
        if (exists(inner)) path = inner;
        for (char& c : path) if (c == '/') c = '\\';
        m = LoadLibraryA(path.c_str());
        if (!m) { std::printf("FAIL load %s (error %lu)\n", path.c_str(), GetLastError()); return false; }
        if (auto init = (bool (*)())sym("InitDll")) CHECK(init(), "InitDll");
#else
#if defined(__aarch64__)
        const std::string inner = path + "/Contents/aarch64-linux/" + stem + ".so";
#else
        const std::string inner = path + "/Contents/x86_64-linux/" + stem + ".so";
#endif
        if (exists(inner)) path = inner;
        if (path.find('/') == std::string::npos) path = "./" + path;
        m = dlopen(path.c_str(), RTLD_LAZY | RTLD_LOCAL);
        if (!m) { std::printf("FAIL load %s\n", dlerror()); return false; }
        auto entry = (bool (*)(void*))sym("ModuleEntry");
        CHECK(entry && sym("ModuleExit"), "ModuleEntry/ModuleExit exported");
        if (entry) CHECK(entry(m), "ModuleEntry");
        CHECK(!sym("_ZN10PluginCore8setParamEif") && !sym("_Z16createPluginCorev"), "internal symbols are exported");
#endif
        auto get = (IPluginFactory * (PLUGIN_API*)())sym("GetPluginFactory");
        if (!get) { std::printf("FAIL no GetPluginFactory\n"); return false; }
        f = get();
        return f != nullptr;
    }
    void unload() {
        if (f) f->release();
#if defined(_WIN32)
        if (auto e = (bool (*)())sym("ExitDll")) e();
        CHECK(FreeLibrary(m), "FreeLibrary");
#else
        if (auto e = (bool (*)())sym("ModuleExit")) e();
        CHECK(dlclose(m) == 0, "dlclose");
#endif
    }
};
static Module gMod;

// ---------------------------------------------------------------- one plugin instance
struct Plug {
    IComponent* c = nullptr;
    IAudioProcessor* p = nullptr;
    IEditController* e = nullptr;
    IMidiMapping* mm = nullptr;
    Handler h;
    bool synth = false;
    int nCore = 0;         // parameters of the core (IDs 0..n-1)
    ParamID bypass = kNoParamId;
    double fs = 48000;
    double ppq = 0;
    int32 mode = kRealtime;
    std::function<void(ProcessContext&)> oddContext; // may spoil what the host says about its transport

    Plug() {
        void* o = nullptr;
        CHECK(gMod.f->createInstance(gMod.cid, IComponent_iid, &o) == kResultOk && o, "createInstance");
        c = (IComponent*)o;
        CHECK(c->initialize(nullptr) == kResultOk, "initialize");
        CHECK(c->queryInterface(IAudioProcessor_iid, (void**)&p) == kResultOk, "IAudioProcessor");
        CHECK(c->queryInterface(IEditController_iid, (void**)&e) == kResultOk, "IEditController");
        if (c->queryInterface(IMidiMapping_iid, (void**)&mm) != kResultOk) mm = nullptr;
        e->setComponentHandler(&h);
        synth = c->getBusCount(kEvent, kInput) > 0;
        for (int32 i = 0; i < e->getParameterCount(); ++i) {
            ParameterInfo pi;
            e->getParameterInfo(i, pi);
            if (pi.flags & ParameterInfo::kIsBypass) bypass = pi.id;
            else if (pi.id == (ParamID)i) ++nCore;
        }
    }
    ~Plug() {
        if (mm) mm->release();
        e->setComponentHandler(nullptr);
        CHECK(h.refs == 1, "component handler leaked (%d refs)", (int)h.refs);
        e->release();
        p->release();
        c->terminate();
        const uint32 r = c->release();
        CHECK(r == 0, "component still has %u references", r);
        CHECK(h.illegal == 0, "restartComponent called %d times at a forbidden moment", (int)h.illegal);
        CHECK(h.begins == h.ends, "beginEdit %d / endEdit %d", (int)h.begins, (int)h.ends);
    }
    bool setup(double rate, int maxBlock, int32 m = kRealtime) {
        fs = rate > 0 ? rate : 44100;
        mode = m;
        ProcessSetup s{m, kSample32, maxBlock, rate};
        h.inCall = true;
        const bool ok = p->setupProcessing(s) == kResultOk;
        h.inCall = false;
        return ok;
    }
    void activate(bool on) {
        h.inCall = true;
        if (on) {
            c->activateBus(kAudio, kInput, 0, true);
            c->activateBus(kAudio, kOutput, 0, true);
            c->activateBus(kEvent, kInput, 0, true);
            CHECK(c->setActive(true) == kResultOk, "setActive(true)");
            p->setProcessing(true);
        } else {
            p->setProcessing(false);
            CHECK(c->setActive(false) == kResultOk, "setActive(false)");
        }
        h.inCall = false;
    }
    void start(double rate, int maxBlock, int32 m = kRealtime) {
        CHECK(setup(rate, maxBlock, m), "setupProcessing(%g, %d)", rate, maxBlock);
        activate(true);
    }
    // Drum instruments only: they may render their sounds in the background and leave out a hit that isn't ready yet, and
    // this check plays faster than real time. Plays the keys used here until they sound (3 s at most: a key may be empty)
    void warm() {
        if (!synth || gMod.sub.find("Drum") == std::string::npos) return;
        static bool empty[128] = {};
        std::vector<float> l(64), r(64);
        float* o[2] = {l.data(), r.data()};
        int sounding = 0;
        for (int16 note : {40, 45, 47, 52}) {
            bool sounds = false;
            for (const double t0 = nowS(); !sounds && !empty[note];) {
                Events on, none;
                on.on(0, note, 0.8f);
                for (int i = 0; i < 20; ++i) { raw(nullptr, 0, o, 2, 64, nullptr, i ? &none : &on); for (float v : l) sounds = sounds || v != 0.f; }
                if (!sounds && nowS() - t0 > 3) empty[note] = true;
                if (!sounds) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            sounding += sounds;
            ParamID stop = 0;
            if (mm && mm->getMidiControllerAssignment(0, 0, 120, stop) == kResultOk) { Changes pc; pc.set(stop, 0, 0.0); pc.set(stop, 1, 1.0); raw(nullptr, 0, o, 2, 64, &pc); }
            for (int i = 0; i < (int)(0.1 * fs / 64); ++i) raw(nullptr, 0, o, 2, 64);
        }
        CHECK(sounding > 0, "no key sounds within 3 s");
    }
    // raw process call; ch: pointers may be null; nIn/nOut = channels per bus (0 = no bus)
    tresult raw(float** in, int nIn, float** out, int nOut, int n, Changes* pc = nullptr, Events* ev = nullptr) {
        ProcessData d;
        AudioBusBuffers ib, ob;
        ib.numChannels = nIn; ib.channelBuffers32 = in;
        ob.numChannels = nOut; ob.channelBuffers32 = out;
        d.processMode = mode;
        d.numSamples = n;
        d.numInputs = nIn > 0 ? 1 : 0; d.inputs = nIn > 0 ? &ib : nullptr;
        d.numOutputs = nOut > 0 ? 1 : 0; d.outputs = nOut > 0 ? &ob : nullptr;
        d.inputParameterChanges = pc;
        d.inputEvents = ev;
        ProcessContext cx = {};
        cx.state = ProcessContext::kTempoValid | ProcessContext::kProjectTimeMusicValid | ProcessContext::kPlaying | ProcessContext::kTimeSigValid |
                   ProcessContext::kBarPositionValid | ProcessContext::kCycleValid | ProcessContext::kCycleActive;
        cx.sampleRate = fs; cx.tempo = 140; cx.projectTimeMusic = ppq;
        cx.timeSigNumerator = 3; cx.timeSigDenominator = 4; cx.barPositionMusic = 3 * std::floor(ppq / 3);
        cx.cycleEndMusic = 1e5;
        if (oddContext) oddContext(cx);
        ppq += n / fs * 140 / 60;
        d.processContext = &cx;
        return p->process(d);
    }
    // whole signal in blocks; before(blockStart, n, changes, events) may add changes
    typedef std::function<void(size_t, int, Changes&, Events&)> Hook;
    void run(const std::vector<float>& iL, const std::vector<float>& iR, std::vector<float>& oL, std::vector<float>& oR, int block, Hook hook = nullptr) {
        const size_t N = iL.size();
        oL.assign(N, 0.f);
        oR.assign(N, 0.f);
        std::vector<float> a = iL, b = iR;
        for (size_t k = 0; k < N; k += (size_t)block) {
            const int n = (int)std::min<size_t>((size_t)block, N - k);
            Changes pc;
            Events ev;
            if (hook) hook(k, n, pc, ev);
            float* in[2] = {a.data() + k, b.data() + k};
            float* out[2] = {oL.data() + k, oR.data() + k};
            raw(in, synth ? 0 : 2, out, 2, n, &pc, &ev);
        }
    }
    double get(ParamID id) { return e->getParamNormalized(id); }
    std::vector<uint8_t> state() { Stream s; CHECK(c->getState(&s) == kResultOk, "getState"); return s.d; }
    tresult load(const std::vector<uint8_t>& d, bool failAtEnd = false) { Stream s; s.d = d; s.failAtEnd = failAtEnd; return c->setState(&s); }
};

// ---------------------------------------------------------------- signals
static std::vector<float> noise(size_t n, unsigned seed, float amp = 0.3f) {
    std::mt19937 r(seed);
    std::uniform_real_distribution<float> u(-amp, amp);
    std::vector<float> v(n);
    for (float& x : v) x = u(r);
    return v;
}
static std::vector<float> sine(size_t n, double f, double fs, float amp) {
    std::vector<float> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = amp * (float)std::sin(2 * 3.141592653589793 * f * (double)i / fs);
    return v;
}
static bool finite(const float* x, size_t n, float limit = 100.f) {
    for (size_t i = 0; i < n; ++i) if (!(std::fabs(x[i]) < limit)) return false;
    return true;
}
static double rmsDb(const std::vector<float>& x, size_t a, size_t b) {
    double s = 0;
    b = std::min(b, x.size());
    for (size_t i = a; i < b; ++i) s += (double)x[i] * x[i];
    return 10 * std::log10(s / std::max<size_t>(1, b - a) + 1e-30);
}
static double peak(const std::vector<float>& x, size_t a, size_t b) {
    double p = 0;
    for (size_t i = a; i < std::min(b, x.size()); ++i) p = std::max(p, (double)std::fabs(x[i]));
    return p;
}
static double maxStep(const std::vector<float>& x, size_t a, size_t b) {
    double p = 0;
    for (size_t i = std::max<size_t>(1, a); i < std::min(b, x.size()); ++i) p = std::max(p, (double)std::fabs(x[i] - x[i - 1]));
    return p;
}
static size_t firstDiff(const std::vector<float>& a, const std::vector<float>& b) {
    for (size_t i = 0; i < a.size(); ++i) if (std::memcmp(&a[i], &b[i], 4)) return i;
    return a.size();
}
static std::string u8(const TChar* t) { std::string s; for (; *t; ++t) s += (char)*t; return s; }
static void playChord(size_t k, int n, Events& ev, double fs) { // 0.6 s on, 0.4 s off, three notes
    const size_t period = (size_t)fs, offAt = (size_t)(0.6 * fs);
    static const int notes[3] = {40, 47, 52};
    for (int i = 0; i < 3; ++i) {
        const size_t on = 17 * (size_t)i, off = offAt + 5 * (size_t)i;
        for (int s = 0; s < n; ++s) {
            const size_t t = (k + (size_t)s) % period;
            if (t == on) ev.on(s, notes[i], 0.8f, 100 + i);
            if (t == off) ev.off(s, notes[i], 100 + i);
        }
    }
}

static double gSeconds = 3;

// ================================================================ sections
static void secFactory() {
    PFactoryInfo fi;
    CHECK(gMod.f->getFactoryInfo(&fi) == kResultOk, "getFactoryInfo");
    CHECK(gMod.f->countClasses() == 1, "one class expected");
    std::printf("  vendor \"%s\", url \"%s\", %s\n", fi.vendor, fi.url, gMod.sub.c_str());
    char hex[40] = {0};
    for (int i = 0; i < 16; ++i) std::snprintf(hex + 2 * i, 3, "%02X", (unsigned)(uint8_t)gMod.cid[i]);
    std::printf("  class id bytes %s\n", hex);
    void* o = nullptr;
    TUID bad;
    std::memcpy(bad, gMod.cid, 16);
    bad[15] ^= 1;
    CHECK(gMod.f->createInstance(bad, IComponent_iid, &o) != kResultOk && !o, "foreign class ID accepted");
    CHECK(gMod.f->createInstance(gMod.cid, IBStream_iid, &o) != kResultOk && !o, "foreign interface accepted");
    IPluginFactory3* f3 = nullptr;
    if (gMod.f->queryInterface(IPluginFactory3_iid, (void**)&f3) == kResultOk && f3) {
        PClassInfoW w;
        CHECK(f3->getClassInfoUnicode(0, &w) == kResultOk && u8(w.name) == gMod.name && !std::memcmp(w.cid, gMod.cid, 16), "getClassInfoUnicode");
        f3->release();
    }
    Plug a; // created and destroyed without ever being set up
    CHECK(a.p->canProcessSampleSize(kSample32) == kResultTrue, "32-bit processing");
}

static void secParams() {
    Plug a;
    std::map<ParamID, int> ids;
    const int32 n = a.e->getParameterCount();
    int hidden = 0, textMiss = 0;
    for (int32 i = 0; i < n; ++i) {
        ParameterInfo pi;
        CHECK(a.e->getParameterInfo(i, pi) == kResultOk, "getParameterInfo(%d)", i);
        CHECK(!ids[pi.id]++, "parameter ID %u used twice", pi.id);
        CHECK(pi.title[0] != 0, "parameter %d without a name", i);
        CHECK(pi.defaultNormalizedValue >= 0 && pi.defaultNormalizedValue <= 1, "default of %s", u8(pi.title).c_str());
        if (pi.flags & ParameterInfo::kIsHidden) ++hidden;
        const double before = a.get(pi.id);
        for (double v : {0.0, 0.13, 0.5, 0.77, 1.0}) {
            String128 s, s2;
            CHECK(a.e->getParamStringByValue(pi.id, v, s) == kResultOk, "text of %s", u8(pi.title).c_str());
            ParamValue back = -1;
            const bool ok = a.e->getParamValueByString(pi.id, s, back) == kResultOk;
            CHECK(ok && back >= 0 && back <= 1, "%s: text \"%s\" not accepted back", u8(pi.title).c_str(), u8(s).c_str());
            if (!ok) continue;
            a.e->getParamStringByValue(pi.id, back, s2);
            if (u8(s) != u8(s2)) { ++textMiss; std::printf("  note: %s \"%s\" typed back gives \"%s\"\n", u8(pi.title).c_str(), u8(s).c_str(), u8(s2).c_str()); }
        }
        for (double v : {-1.0, 2.0, 1e30, (double)NAN}) { String128 s; a.e->getParamStringByValue(pi.id, v, s); }
        CHECK(a.get(pi.id) == before, "asking for texts changed %s", u8(pi.title).c_str());
        for (double v : {0.0, 1.0}) {
            CHECK(a.e->setParamNormalized(pi.id, v) == kResultOk && std::fabs(a.get(pi.id) - v) < 1e-6, "set/get %s", u8(pi.title).c_str());
        }
        a.e->setParamNormalized(pi.id, before);
    }
    ParameterInfo pi;
    String128 s;
    CHECK(a.e->getParameterInfo(n, pi) != kResultOk && a.e->getParameterInfo(-1, pi) != kResultOk, "out-of-range index accepted");
    for (ParamID bad : {(ParamID)a.nCore, (ParamID)99999, (ParamID)0x80000000u, (ParamID)0xFFFFFFF0u}) {
        CHECK(a.e->setParamNormalized(bad, 0.5) != kResultOk, "unknown parameter %u accepted", bad);
        CHECK(a.e->getParamStringByValue(bad, 0.5, s) != kResultOk, "unknown parameter %u has a text", bad);
        a.e->getParamNormalized(bad);
    }
    CHECK(a.synth || a.bypass != kNoParamId, "effect without a bypass parameter");
    if (a.synth) {
        CHECK(a.mm != nullptr, "instrument without IMidiMapping");
        for (int cc : {1, 2, 11, 64, 74, 120, 121, 123, (int)kAfterTouch, (int)kPitchBend}) {
            ParamID id0 = 0, id = 0;
            CHECK(a.mm && a.mm->getMidiControllerAssignment(0, 0, (CtrlNumber)cc, id0) == kResultTrue && ids.count(id0), "controller %d not mapped", cc);
            for (int ch = 1; ch < 16; ++ch) CHECK(a.mm && a.mm->getMidiControllerAssignment(0, (int16)ch, (CtrlNumber)cc, id) == kResultTrue && id == id0, "controller %d on channel %d", cc, ch);
        }
    }
    std::printf("  %d parameters (%d core, %d hidden), %d texts not stable\n", n, a.nCore, hidden, textMiss);
}

static void randomize(Plug& a, unsigned seed) {
    std::mt19937 r(seed);
    std::uniform_real_distribution<double> u(0, 1);
    for (int i = 0; i < a.nCore; ++i) a.e->setParamNormalized((ParamID)i, u(r));
}

static void secState() {
    std::vector<uint8_t> st;
    for (unsigned seed = 1; seed <= 6; ++seed) {
        Plug a, b;
        randomize(a, seed);
        const bool by = a.bypass != kNoParamId && seed % 2 == 0;
        if (by) a.e->setParamNormalized(a.bypass, 1);
        st = a.state();
        CHECK(b.load(st, seed % 3 == 0) == kResultOk, "setState");
        for (int i = 0; i < a.nCore; ++i) CHECK(a.get((ParamID)i) == b.get((ParamID)i), "parameter %d differs after loading", i);
        if (a.bypass != kNoParamId) CHECK(b.get(b.bypass) == (by ? 1.0 : 0.0), "bypass not restored");
        CHECK(b.state() == st, "state bytes differ after a round trip");
        Stream s;
        s.d = st;
        CHECK(b.e->setComponentState(&s) == kResultOk, "setComponentState");
        CHECK(b.state() == st, "setComponentState changed the state");
        if (by) { // a state without the bypass block (older version) means "not bypassed" and loads the same values
            std::vector<uint8_t> old(st.begin(), st.end() - 12);
            CHECK(b.load(old) == kResultOk && b.get(b.bypass) == 0.0, "older state");
            for (int i = 0; i < a.nCore; ++i) CHECK(a.get((ParamID)i) == b.get((ParamID)i), "older state: parameter %d", i);
        }
        Stream q;
        q.noCount = true;
        CHECK(a.c->getState(&q) == kResultOk && q.d == st, "getState with a host that does not report the size");
    }
    Plug a;
    const std::vector<uint8_t> good = a.state();
    for (size_t len = 0; len < good.size(); ++len) {
        if (len == 16 + 4 * (size_t)a.nCore) { // extra data follows the parameters: a state from before it existed has to load
            CHECK(a.load(std::vector<uint8_t>(good.begin(), good.begin() + (long)len)) == kResultOk, "state without the extra data refused");
            CHECK(a.load(good) == kResultOk && a.state() == good, "the full state after the one without extra data");
            continue;
        }
        CHECK(a.load(std::vector<uint8_t>(good.begin(), good.begin() + (long)len)) != kResultOk, "truncated state (%d bytes) accepted", (int)len);
        CHECK(a.state() == good, "truncated state changed something");
    }
    std::mt19937 r(5);
    for (int k = 0; k < 200; ++k) {
        std::vector<uint8_t> junk((size_t)(r() % 400));
        for (auto& x : junk) x = (uint8_t)r();
        if (k % 2 && junk.size() > 16) std::memcpy(junk.data(), good.data(), 16); // valid header, junk values (NaN, huge)
        a.load(junk);
        for (int i = 0; i < a.nCore; ++i) { const double v = a.get((ParamID)i); CHECK(v >= 0 && v <= 1, "junk state left parameter %d at %g", i, v); }
    }
    { // large extra data, as a plugin with much to remember would save it: 1 MB was too much once
        std::vector<uint8_t> big = good;
        const uint32_t x[2] = {0x41525458u, 3000000u}; // 'XTRA'
        big.insert(big.end(), (const uint8_t*)x, (const uint8_t*)x + 8);
        big.resize(big.size() + x[1]);
        CHECK(a.load(good) == kResultOk && a.load(big) == kResultOk, "a state with 3 MB of extra data refused");
        for (int i = 0; i < a.nCore; ++i) { float v; std::memcpy(&v, good.data() + 16 + 4 * i, 4); CHECK(a.get((ParamID)i) == v, "large state: parameter %d", i); }
        CHECK(a.load(good) == kResultOk && a.state() == good, "the normal state after the large one");
    }
    // header claiming a huge parameter count
    std::vector<uint8_t> h = good;
    h[8] = h[9] = h[10] = h[11] = 0xFF;
    CHECK(a.load(h) != kResultOk, "state with a huge count accepted");
    CHECK(a.c->setState(nullptr) != kResultOk && a.c->getState(nullptr) != kResultOk, "null stream");
}

struct Guarded { // buffer with canaries around it
    std::vector<float> v;
    int n;
    explicit Guarded(int len) : v((size_t)len + 64, 1234.5f), n(len) {}
    float* p() { return v.data() + 32; }
    bool ok() const {
        for (int i = 0; i < 32; ++i) if (v[(size_t)i] != 1234.5f || v[(size_t)(32 + n + i)] != 1234.5f) return false;
        return true;
    }
};

struct CallsBack : Changes { // a host that sets the plugin up again while it is inside process()
    Plug* a = nullptr;
    tresult setup = kResultOk, active = kResultOk;
    int32 PLUGIN_API getParameterCount() override {
        ProcessSetup s{kRealtime, kSample32, 64, 96000};
        setup = a->p->setupProcessing(s);
        active = a->c->setActive(true);
        return Changes::getParameterCount();
    }
};

static void secBlocks() {
    {
        Plug a;
        a.start(48000, 512);
        std::vector<float> l = noise(512, 4), r = l;
        float* io[2] = {l.data(), r.data()};
        CallsBack cb;
        cb.a = &a;
        const double t0 = nowS();
        a.raw(io, a.synth ? 0 : 2, io, 2, 512, &cb);
        CHECK(nowS() - t0 < 1, "set up from inside process(): waited %.1f s for itself", nowS() - t0);
        CHECK(cb.setup != kResultOk && cb.active != kResultOk, "set up from inside process(): accepted");
        CHECK(finite(l.data(), 512) && finite(r.data(), 512), "set up from inside process(): bad output");
        CHECK(a.setup(96000, 64), "a normal setup after that");
        a.activate(false);
    }
    { // what hosts say about bars and loops may be nonsense; long and automated blocks are split
        Plug a;
        a.start(48000, 256);
        std::mt19937 rng(9);
        const double odd[] = {NAN, INFINITY, -1e300, 1e300, -7.3, 0, 2.5, 1e-12};
        const int32 sig[] = {0, -3, 1, 3, 7, 4, 64, 0x7FFFFFFF};
        a.oddContext = [&](ProcessContext& c) {
            if (rng() % 2) c.barPositionMusic = odd[rng() % 8];
            if (rng() % 2) { c.timeSigNumerator = sig[rng() % 8]; c.timeSigDenominator = sig[rng() % 8]; }
            if (rng() % 2) { c.cycleStartMusic = odd[rng() % 8]; c.cycleEndMusic = odd[rng() % 8]; }
            if (rng() % 8 == 0) c.projectTimeMusic = odd[rng() % 8];
            if (rng() % 4 == 0) c.state = (uint32)rng() & ~(uint32)ProcessContext::kTempoValid;
        };
        for (int b = 0; b < 400; ++b) {
            const int n = b % 3 ? 512 : 1500;
            std::vector<float> l = noise((size_t)n, (unsigned)b), r = l;
            float* io[2] = {l.data(), r.data()};
            Changes pc;
            Events ev;
            if (b % 2) { pc.set(0, 100, 0.2); pc.set(0, n - 1, 0.8); }
            if (a.synth && b % 5 == 0) ev.on((int)(rng() % 500), 36 + (int)(rng() % 60), 0.8f);
            a.raw(io, a.synth ? 0 : 2, io, 2, n, &pc, &ev);
            CHECK(finite(l.data(), (size_t)n) && finite(r.data(), (size_t)n), "odd bar or loop: bad output in block %d", b);
        }
        a.activate(false);
    }
    { // process() before setupProcessing()/setActive(), then setActive() without setup
        Plug a;
        std::vector<float> l = noise(64, 1), r = l;
        float* io[2] = {l.data(), r.data()};
        a.raw(io, a.synth ? 0 : 2, io, 2, 64);
        CHECK(finite(l.data(), 64) && finite(r.data(), 64), "process before setup");
        a.activate(true);
        a.raw(io, a.synth ? 0 : 2, io, 2, 64);
        CHECK(finite(l.data(), 64), "process after setActive only");
        a.activate(false);
    }
    const int maxB = 512;
    Plug a;
    a.start(48000, maxB);
    std::mt19937 rng(3);
    for (int round = 0; round < 3; ++round)
        for (int n : {0, 1, 2, 3, 7, 13, 31, 32, 33, 64, 127, 128, 255, 511, 512, 513, 1024, 1031, 3001, 0, 1}) {
            Guarded l(n), r(n), x(n), y(n);
            const std::vector<float> s = noise((size_t)n, rng());
            std::copy(s.begin(), s.end(), l.p());
            std::copy(s.begin(), s.end(), r.p());
            Events ev;
            Changes pc;
            if (a.synth) { if (round % 2 == 0) ev.on(0, 40 + (n % 20), 0.7f); else for (int k = 0; k < 20; ++k) ev.off(n + 100, 40 + k); } // offset past the end
            pc.set((ParamID)(rng() % (unsigned)a.nCore), n > 0 ? (int)(rng() % (unsigned)n) : 0, 0.5);
            float* in[2] = {l.p(), r.p()};
            float* out[2] = {x.p(), y.p()};
            CHECK(a.raw(in, a.synth ? 0 : 2, out, 2, n, &pc, &ev) == kResultOk, "process(%d)", n);
            CHECK(l.ok() && r.ok() && x.ok() && y.ok(), "block of %d (max %d): wrote outside the buffer", n, maxB);
            CHECK(finite(x.p(), (size_t)n) && finite(y.p(), (size_t)n), "block of %d: bad output", n);
        }
    a.activate(false);
    { // maxSamplesPerBlock 0 and 1
        for (int mb : {0, 1}) {
            Plug b;
            b.start(44100, mb);
            std::vector<float> l = noise(300, 2), r = l;
            float* io[2] = {l.data(), r.data()};
            b.raw(io, b.synth ? 0 : 2, io, 2, 300);
            CHECK(finite(l.data(), 300), "max block %d", mb);
            b.activate(false);
        }
    }
}

static void secRates() {
    for (double fs : {44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0, 0.0, 8000.0}) {
        Plug a;
        for (int pass = 0; pass < 2; ++pass) { // the second pass: re-configured while it was in use
            a.start(fs, pass ? 1024 : 480, pass ? kOffline : kRealtime);
            a.warm();
            const size_t N = (size_t)(a.fs * 0.8);
            std::vector<float> oL, oR;
            a.run(sine(N, 82.4, a.fs, 0.4f), sine(N, 110, a.fs, 0.4f), oL, oR, pass ? 1024 : 480, [&](size_t k, int n, Changes&, Events& ev) { if (a.synth) playChord(k, n, ev, a.fs); });
            CHECK(finite(oL.data(), N) && finite(oR.data(), N), "fs %g: bad output", fs);
            CHECK(rmsDb(oL, 0, N) > -80, "fs %g: silent (%.1f dB)", fs, rmsDb(oL, 0, N));
            if (!pass) std::printf("  fs %6.0f: latency %u, tail %u, rms %.1f dB\n", fs, a.p->getLatencySamples(), a.p->getTailSamples(), rmsDb(oL, 0, N));
            a.activate(false);
        }
    }
    Plug a;
    ProcessSetup s{kRealtime, kSample64, 512, 48000};
    CHECK(a.p->setupProcessing(s) != kResultOk || a.p->canProcessSampleSize(kSample64) == kResultTrue, "64-bit setup accepted although unsupported");
}

static void secBuffers() {
    const int B = 256;
    const size_t N = 48000;
    const std::vector<float> L = noise(N, 11), R = noise(N, 12);
    auto render = [&](int kind, std::vector<float>& oL, std::vector<float>& oR) {
        Plug a;
        a.start(48000, B);
        oL.assign(N, 0.f);
        oR.assign(N, 0.f);
        std::vector<float> l = L, r = R;
        for (size_t k = 0; k + B <= N; k += B) {
            float *in[2] = {l.data() + k, r.data() + k}, *out[2] = {oL.data() + k, oR.data() + k};
            if (kind == 1) { out[0] = in[0]; out[1] = in[1]; }          // in-place
            if (kind == 2) { out[0] = in[1]; out[1] = in[0]; }          // swapped
            Changes pc;
            if (kind == 3) for (int i = 1; i < 4; ++i) pc.set(0, i * 64, 0.5); // forces sub-blocks (value unchanged below)
            Events ev;
            if (a.synth) playChord(k, B, ev, 48000);
            a.raw(in, a.synth ? 0 : 2, out, 2, B, kind == 3 ? nullptr : &pc, &ev);
            if (kind == 1 || kind == 2) { std::copy(out[0], out[0] + B, oL.data() + k); std::copy(out[1], out[1] + B, oR.data() + k); }
        }
        a.activate(false);
    };
    std::vector<float> r0, r1, a0, a1;
    render(0, r0, r1);
    render(0, a0, a1);
    const bool deterministic = firstDiff(r0, a0) == N && firstDiff(r1, a1) == N;
    std::printf("  two fresh instances render %s\n", deterministic ? "identical output" : "different output (random start phases)");
    if (deterministic) {
        render(1, a0, a1);
        CHECK(firstDiff(r0, a0) == N && firstDiff(r1, a1) == N, "in-place buffers change the output");
        render(2, a0, a1);
        CHECK(firstDiff(r0, a0) == N && firstDiff(r1, a1) == N, "swapped buffers change the output");
    }
    { // null and missing channels
        Plug a;
        a.start(48000, B);
        std::vector<float> l = noise(B, 1), r = l, o1(B), o2(B), o3(B, 1.f);
        float* inN[2] = {nullptr, nullptr};
        float* in1[2] = {l.data(), nullptr};
        float* outA[2] = {o1.data(), o2.data()};
        float* outN[2] = {nullptr, nullptr};
        float* outH[2] = {o1.data(), nullptr};
        float* outSame[2] = {o1.data(), o1.data()};
        float* out3[3] = {o1.data(), o2.data(), o3.data()};
        const int ni = a.synth ? 0 : 2;
        for (int k = 0; k < 4; ++k) {
            a.raw(inN, ni, outA, 2, B); CHECK(finite(o1.data(), B), "null inputs");
            a.raw(in1, ni, outA, 2, B); CHECK(finite(o1.data(), B), "null right input");
            a.raw(in1, ni, outN, 2, B);
            a.raw(in1, ni, outH, 2, B); CHECK(finite(o1.data(), B), "null right output");
            a.raw(in1, ni, outSame, 2, B); CHECK(finite(o1.data(), B), "both outputs in one buffer");
            a.raw(nullptr, 0, outA, 2, B); CHECK(finite(o1.data(), B), "no input bus");
            a.raw(in1, ni, nullptr, 0, B);
            a.raw(nullptr, ni, nullptr, 2, B);
            a.raw(in1, ni ? 1 : 0, outA, 1, B); CHECK(finite(o1.data(), B), "one channel");
            a.raw(in1, ni, out3, 3, B); CHECK(o3[0] == 0.f && o3[B - 1] == 0.f, "third output channel not cleared");
        }
        a.activate(false);
    }
    { // arrangements
        Plug a;
        SpeakerArrangement st = SpeakerArr::kStereo, mo = SpeakerArr::kMono, s51 = SpeakerArr::k51, got = 0;
        const int ni = a.synth ? 0 : 1;
        CHECK(a.p->setBusArrangements(&st, ni, &st, 1) == kResultTrue, "stereo refused");
        CHECK(a.p->setBusArrangements(&s51, ni, &s51, 1) != kResultTrue, "5.1 accepted");
        CHECK(a.p->getBusArrangement(kOutput, 0, got) == kResultOk && got == st, "arrangement after a refusal");
        a.p->setBusArrangements(nullptr, 0, nullptr, 0);
        if (!a.synth) {
            const std::vector<float> M = noise(N, 21);
            std::vector<float> sL, sR, mL(N), t0(N), t1(N);
            { Plug b; b.start(48000, B); b.run(M, M, sL, sR, B); b.activate(false); }
            CHECK(a.p->setBusArrangements(&mo, 1, &mo, 1) == kResultTrue, "mono refused");
            BusInfo bi;
            CHECK(a.c->getBusInfo(kAudio, kOutput, 0, bi) == kResultOk && bi.channelCount == 1, "mono bus info");
            a.start(48000, B);
            std::vector<float> in = M;
            for (size_t k = 0; k + B <= N; k += B) { float *i[1] = {in.data() + k}, *o[1] = {mL.data() + k}; a.raw(i, 1, o, 1, B); }
            a.activate(false);
            const size_t full = N - N % B;
            mL.resize(full); sL.resize(full);
            if (deterministic) CHECK(firstDiff(sL, mL) == full, "mono output is not the left channel of dual mono");
            Plug b;
            CHECK(b.p->setBusArrangements(&mo, 1, &st, 1) == kResultTrue, "mono to stereo refused");
            CHECK(b.p->setBusArrangements(&st, 1, &mo, 1) != kResultTrue, "stereo to mono accepted");
            b.start(48000, B);
            for (size_t k = 0; k + B <= N; k += B) { float *i[1] = {in.data() + k}, *o[2] = {t0.data() + k, t1.data() + k}; b.raw(i, 1, o, 2, B); }
            b.activate(false);
            t0.resize(full); t1.resize(full); sR.resize(full);
            if (deterministic) CHECK(firstDiff(sL, t0) == full && firstDiff(sR, t1) == full, "mono to stereo differs from dual mono");
        }
    }
}

static void secAutomation() {
    std::mt19937 rng(9);
    std::uniform_real_distribution<double> u(0, 1);
    for (int B : {4096, 300, 32}) { // every parameter moves, several points per block, in random queue order
        Plug a;
        a.start(48000, B);
        const size_t N = 48000 * 3;
        std::vector<double> last((size_t)a.nCore, -1);
        std::vector<float> oL, oR;
        const double t0 = nowS();
        a.run(noise(N, 5), noise(N, 6), oL, oR, B, [&](size_t k, int n, Changes& pc, Events& ev) {
            if (a.synth) playChord(k, n, ev, 48000);
            std::vector<int> order((size_t)a.nCore);
            for (int i = 0; i < a.nCore; ++i) order[(size_t)i] = i;
            std::shuffle(order.begin(), order.end(), rng);
            for (int i : order) {
                if (rng() % 3) continue;
                ParameterInfo pi;
                a.e->getParameterInfo(i, pi);
                if (pi.stepCount > 1 && rng() % 8) continue;
                const int cnt = 1 + (int)(rng() % 5);
                std::vector<int> at;
                for (int c = 0; c < cnt; ++c) at.push_back((int)(rng() % (unsigned)n));
                std::sort(at.begin(), at.end());
                for (int o : at) pc.set((ParamID)i, o, last[(size_t)i] = u(rng));
            }
        });
        CHECK(finite(oL.data(), N) && finite(oR.data(), N), "automation in blocks of %d: bad output", B);
        for (int i = 0; i < a.nCore; ++i) {
            ParameterInfo pi;
            a.e->getParameterInfo(i, pi);
            const double tol = pi.stepCount > 0 ? 0.5 / pi.stepCount + 1e-6 : 1e-6;
            if (last[(size_t)i] >= 0) {
                const double got = a.get((ParamID)i);
                if (!(std::fabs(got - last[(size_t)i]) <= tol)) std::printf("  note: %s ends at %.4f, last point was %.4f (linked parameter?)\n", u8(pi.title).c_str(), got, last[(size_t)i]);
            }
        }
        std::printf("  blocks of %4d, all parameters moving: %.1f %% of real time\n", B, 100 * (nowS() - t0) / 3.0);
        a.activate(false);
    }
    { // values given in a 0-sample call count
        Plug a;
        a.start(48000, 512);
        Changes pc;
        for (int i = 0; i < a.nCore; ++i) { pc.set((ParamID)i, 0, 0.1); pc.set((ParamID)i, 0, 1.0); }
        a.raw(nullptr, 0, nullptr, 0, 0, &pc);
        int ok = 0;
        for (int i = 0; i < a.nCore; ++i) ok += a.get((ParamID)i) == 1.0;
        CHECK(ok >= a.nCore - 1, "parameter flush: only %d of %d values arrived", ok, a.nCore);
        a.activate(false);
    }
    { // everything changes in one block (a preset load seen from the host): the queue order must not matter
        const size_t N = 24000;
        std::vector<float> l[3], r[3];
        for (int k = 0; k < 3; ++k) {
            Plug a;
            a.start(48000, 512);
            a.run(noise(N, 5), noise(N, 6), l[k], r[k], 512, [&](size_t p, int n, Changes& pc, Events& ev) {
                if (a.synth) playChord(p, n, ev, 48000);
                if (p != 10 * 512) return;
                for (int i = 0; i < a.nCore; ++i) { const int id = k == 1 ? a.nCore - 1 - i : i; pc.set((ParamID)id, 100, ((id * 37) % 11) / 10.0); }
            });
            a.activate(false);
        }
        if (firstDiff(l[0], l[2]) == N) CHECK(firstDiff(l[0], l[1]) == N && firstDiff(r[0], r[1]) == N, "the order of parameter queues changes the sound (sample %d)", (int)firstDiff(l[0], l[1]));
    }
    { // the host echoes old values to the controller while automation plays: the audio side must win
        Plug a;
        a.start(48000, 512);
        std::vector<float> l(512), r(512);
        float* io[2] = {l.data(), r.data()};
        Changes pc;
        pc.set(0, 0, 0.8);
        a.raw(io, a.synth ? 0 : 2, io, 2, 512, &pc);
        a.e->setParamNormalized(0, 0.2);
        CHECK(std::fabs(a.get(0) - 0.8) < 1e-6, "a late controller echo overwrote automation");
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        a.e->setParamNormalized(0, 0.2);
        CHECK(std::fabs(a.get(0) - 0.2) < 1e-6, "controller value ignored after automation ended");
        a.activate(false);
    }
}

static double decayAfter(Plug& a, double seconds) { // rms in the last 0.25 s
    const size_t N = (size_t)(a.fs * seconds);
    std::vector<float> z(N, 0.f), oL, oR;
    a.run(z, z, oL, oR, 512);
    CHECK(finite(oL.data(), N), "bad output in the release");
    return rmsDb(oL, N - (size_t)(a.fs / 4), N);
}

static void secMidi() {
    { Plug a; if (!a.synth) { std::printf("  (effect)\n"); return; } }
    std::vector<float> L(48000), R(48000);
    const double rel = 25;
    auto hold = [&](Plug& a, Events& ev, Changes* pc = nullptr) {
        float* out[2] = {L.data(), R.data()};
        a.raw(nullptr, 0, out, 2, 512, pc, &ev);
        Events none;
        for (int k = 1; k < 90; ++k) { float* o[2] = {L.data() + 512 * k, R.data() + 512 * k}; a.raw(nullptr, 0, o, 2, 512, nullptr, &none); }
        CHECK(finite(L.data(), 46080), "bad output");
        return rmsDb(L, 0, 46080);
    };
    { // note-off in a 0-sample call; note-off by note ID only; note-off past the end of the block
        const char* what[3] = {"note-off in a 0-sample call", "note-off addressed by note ID", "note-off past the block end"};
        for (int k = 0; k < 3; ++k) {
            Plug a;
            a.start(48000, 512);
            a.warm();
            Events on, off;
            on.on(3, 45, 0.8f, 777);
            const double lv = hold(a, on);
            CHECK(lv > -70, "%s: the note is silent (%.1f dB)", what[k], lv);
            if (k == 0) { off.off(0, 45, 777); a.raw(nullptr, 0, nullptr, 0, 0, nullptr, &off); }
            else {
                off.off(k == 2 ? 99999 : 0, k == 1 ? -1 : 45, 777);
                float* o[2] = {L.data(), R.data()};
                a.raw(nullptr, 0, o, 2, 64, nullptr, &off);
            }
            const double d = decayAfter(a, rel);
            CHECK(d < lv - 40, "%s: note hangs (%.1f dB, was %.1f)", what[k], d, lv);
            a.activate(false);
        }
    }
    { // 12000 events in one block: note-offs come last and must all arrive
        Plug a;
        a.start(48000, 512);
        Events ev;
        for (int k = 0; k < 6000; ++k) ev.on(k % 256, 36 + k % 60, 0.6f);
        for (int k = 0; k < 6000; ++k) ev.off(256 + k % 200, 36 + k % 60);
        const double lv = hold(a, ev), d = decayAfter(a, rel);
        CHECK(d < std::max(-60.0, lv - 40) || d < -90, "event flood: notes hang (%.1f dB, was %.1f)", d, lv);
        a.activate(false);
    }
    { // very soft notes sound, velocity 0 does not
        Plug a, b;
        a.start(48000, 512);
        b.start(48000, 512);
        a.warm(); b.warm();
        Events s, z;
        s.on(0, 45, 0.003f);
        z.on(0, 45, 0.f);
        hold(a, s);
        CHECK(peak(L, 0, 46080) > 0, "velocity 0.003 is silent");
        const double zero = hold(b, z);
        CHECK(zero < -70, "velocity 0 makes sound (%.1f dB)", zero);
        a.activate(false);
        b.activate(false);
    }
    { // bend and wheel through the mapped parameters; all-notes-off; stale events do not survive a restart
        Plug a;
        a.start(48000, 512);
        a.warm();
        ParamID bend = 0, off = 0, sus = 0;
        a.mm->getMidiControllerAssignment(0, 0, kPitchBend, bend);
        a.mm->getMidiControllerAssignment(0, 3, 123, off);
        a.mm->getMidiControllerAssignment(0, 0, 64, sus);
        Events on;
        on.on(0, 45, 0.8f);
        Changes pc;
        for (int i = 0; i < 20; ++i) pc.set(bend, i * 20, 0.5 + 0.02 * i);
        pc.set(bend, 500, 0.5);
        pc.set(sus, 10, 1.0);
        const double lv = hold(a, on, &pc);
        Changes stop;
        stop.set(sus, 0, 0.0);
        stop.set(off, 1, 0.0);
        float* o[2] = {L.data(), R.data()};
        a.raw(nullptr, 0, o, 2, 64, &stop);
        const double d = decayAfter(a, rel);
        CHECK(d < lv - 40, "all-notes-off: note hangs (%.1f dB)", d);
        Events late;
        late.on(0, 50, 0.9f);
        a.raw(nullptr, 0, nullptr, 0, 0, nullptr, &late); // queued...
        a.activate(false);                                 // ...but the host stops
        a.activate(true);
        const double q = decayAfter(a, 1);
        CHECK(q < -70, "a note queued before a restart sounds after it (%.1f dB)", q);
        a.activate(false);
    }
}

static void secBypass() {
    { Plug a; if (a.bypass == kNoParamId) { std::printf("  (no bypass parameter)\n"); return; } }
    for (double fs : {44100.0, 96000.0})
        for (int B : {512, 37}) {
            Plug a;
            a.start(fs, B);
            const size_t lat = a.p->getLatencySamples(), N = (size_t)(fs * 1.6) + 4 * lat, on = (size_t)(fs * 0.4) + 2 * lat, off = on + (size_t)(fs * 0.5) + lat;
            const std::vector<float> iL = noise(N, 31), iR = noise(N, 32);
            std::vector<float> oL, oR;
            a.run(iL, iR, oL, oR, B, [&](size_t k, int n, Changes& pc, Events&) {
                if (on >= k && on < k + (size_t)n) pc.set(a.bypass, (int)(on - k), 1.0);
                if (off >= k && off < k + (size_t)n) pc.set(a.bypass, (int)(off - k), 0.0);
            });
            const size_t fade = (size_t)(0.02 * fs);
            size_t bad = 0;
            for (size_t i = on + fade; i < off - 32; ++i) bad += oL[i] != iL[i - lat] || oR[i] != iR[i - lat];
            CHECK(bad == 0, "fs %g, block %d: bypassed output differs from the delayed input in %d samples", fs, B, (int)bad);
            size_t same = 0;
            for (size_t i = on - 4000; i < on - 32; ++i) same += oL[i] == iL[i - lat];
            CHECK(finite(oL.data(), N), "bypass: bad output");
            if (B == 512 && fs == 44100.0) std::printf("  latency %d, null exact, %d/%d samples equal before the switch\n", (int)lat, (int)same, 3968);
            a.activate(false);
        }
    { // click-free on a sine: no larger step than wet or dry alone
        Plug a;
        a.start(48000, 256);
        const size_t N = 48000 * 3;
        const std::vector<float> in = sine(N, 110, 48000, 0.4f);
        std::vector<float> oL, oR;
        a.run(in, in, oL, oR, 256, [&](size_t k, int, Changes& pc, Events&) {
            if (k >= 48000 && (k / 256) % 23 == 0) pc.set(a.bypass, 100, (k / 256 / 23) % 2 ? 1.0 : 0.0);
        });
        const double wet = maxStep(oL, 24000, 48000), dry = maxStep(in, 0, N), sw = maxStep(oL, 48000, N);
        const double lim = 1.3 * std::max(wet, dry) + 2.0 * (peak(oL, 24000, 48000) + 0.4) * 1.5 / (0.012 * 48000);
        CHECK(sw <= lim, "switching bypass clicks: step %.4f (wet %.4f, dry %.4f, limit %.4f)", sw, wet, dry, lim);
        std::printf("  largest step: wet %.4f, dry %.4f, while switching %.4f\n", wet, dry, sw);
        a.activate(false);
    }
    { // opens bypassed from a saved state, without a fade
        Plug a, b;
        a.e->setParamNormalized(a.bypass, 1);
        b.load(a.state());
        b.start(48000, 256);
        const size_t lat = b.p->getLatencySamples(), N = 9600 + lat;
        const std::vector<float> in = noise(N, 4);
        std::vector<float> oL, oR;
        b.run(in, in, oL, oR, 256);
        size_t bad = 0;
        for (size_t i = 0; i < N; ++i) bad += oL[i] != (i < lat ? 0.f : in[i - lat]);
        CHECK(bad == 0, "loaded bypassed: %d samples differ", (int)bad);
        b.activate(false);
    }
}

static void secSilence() {
    Plug a;
    a.start(48000, 256);
    const size_t N = 48000;
    std::vector<float> z(N, 0.f), oL, oR;
    a.run(z, z, oL, oR, 256);
    CHECK(finite(oL.data(), N) && finite(oR.data(), N), "silence: bad output");
    std::printf("  output with silent input: %.1f dB\n", rmsDb(oL, N / 2, N));
    if (a.synth) { CHECK(rmsDb(oL, 0, N) < -100, "synth makes sound without notes"); a.activate(false); return; }
    const std::vector<float> s = sine(N, 110, 48000, 0.3f);
    a.run(s, s, oL, oR, 256);
    const double before = rmsDb(oL, N / 2, N);
    for (float bad : {(float)NAN, (float)INFINITY, -(float)INFINITY, 1e38f, 1e30f}) {
        std::vector<float> x(4096, bad);
        for (size_t i = 0; i < x.size(); i += 3) x[i] = 0.1f;
        a.run(x, x, oL, oR, 256);
        for (float v : oL) if (!std::isfinite(v)) { CHECK(false, "input %g: NaN/Inf at the output", bad); break; }
    }
    for (int k = 0; k < 5; ++k) a.run(s, s, oL, oR, 256);
    const double after = rmsDb(oL, N / 2, N);
    CHECK(finite(oL.data(), N), "does not recover from bad input");
    CHECK(after > before - 12, "after bad input: %.1f dB, before %.1f dB", after, before);
    if (after > before + 6) std::printf("  note: 5 s after a burst at +40 dBFS the level is %.1f dB, before %.1f dB\n", after, before);
    { // denormals in, and a decaying tail, must not cost much
        std::vector<float> d(N, 1e-39f);
        const double t0 = nowS();
        a.run(s, s, oL, oR, 256);
        const double t1 = nowS();
        a.run(d, d, oL, oR, 256);
        const double t2 = nowS();
        std::printf("  1 s of signal %.1f ms, 1 s of denormals %.1f ms\n", 1e3 * (t1 - t0), 1e3 * (t2 - t1));
    }
    a.activate(false);
}

static bool gGui = true;
static bool dragSomething(HostWin& w, Loop& loop, Plug& a, float scale) {
    // knob centres of the common layouts, below the CRT (whose menus could block)
    static const int ys[] = {182, 148, 215, 142, 209, 170, 195, 160, 130, 225};
    for (int y : ys)
        for (int x = 50; x <= 350; x += 20) {
            const int e0 = a.h.edits;
            w.mouse(0, (int)((x + .5f) * scale), (int)((y + .5f) * scale));
            w.mouse(1, (int)((x + .5f) * scale), (int)((y - 9.5f) * scale));
            w.mouse(1, (int)((x + .5f) * scale), (int)((y - 24.5f) * scale));
            w.mouse(2, (int)((x + .5f) * scale), (int)((y - 24.5f) * scale));
            loop.run(0.02);
            if (a.h.edits > e0) return true;
        }
    return false;
}

static void secGui() {
    if (!gGui || !guiAvailable()) { std::printf("  SKIPPED (no display)\n"); return; }
    Loop loop;
    Plug a, b;
    a.start(48000, 256);
    IPlugView* v = a.e->createView(ViewType::kEditor);
    CHECK(v != nullptr, "createView");
    if (!v) return;
#if defined(_WIN32)
    const char* type = kPlatformTypeHWND;
#else
    const char* type = kPlatformTypeX11EmbedWindowID;
#endif
    CHECK(v->isPlatformTypeSupported(type) == kResultTrue && v->isPlatformTypeSupported(kPlatformTypeNSView) != kResultTrue, "platform type");
    ViewRect r;
    CHECK(v->getSize(&r) == kResultOk && r.getWidth() >= 400 && r.getHeight() >= 270, "getSize %dx%d", r.getWidth(), r.getHeight());
    const int W0 = r.getWidth(), H0 = r.getHeight();
    HostWin win(W0, H0);
    CHECK(v->attached(nullptr, type) != kResultOk, "attached(null)");
    CHECK(v->attached(win.handle(), "nonsense") != kResultOk, "attached(wrong type)");
    int cw = 0, ch = 0;
    double openMs = 0;
    for (int k = 0; k < 20; ++k) {
        Frame f;
        f.win = &win;
        f.loop = &loop;
        const bool late = k % 5 == 4; // some hosts set the frame after attaching
        if (!late) v->setFrame(&f);
        const double t0 = nowS();
        CHECK(v->attached(win.handle(), type) == kResultOk, "attached #%d", k);
        openMs = std::max(openMs, 1e3 * (nowS() - t0));
        if (late) v->setFrame(&f);
#if !defined(_WIN32)
        CHECK(loop.registered() == 2, "run loop has %d handlers (event + timer expected)", loop.registered());
#endif
        loop.run(k == 0 ? 0.3 : 0.05);
        CHECK(win.child(cw, ch) && cw == W0 && ch == H0, "child window %dx%d, view %dx%d", cw, ch, W0, H0);
        if (k == 0) CHECK(dragSomething(win, loop, a, (float)W0 / 400.f), "dragging a knob sends no edits");
        if (k == 1) { // the host resizes the window
            CHECK(v->canResize() == kResultTrue, "canResize");
            for (int w : {400, 433, 600, 777, 800, 1000, 1200, 1600, 5000, 100}) {
                ViewRect q(0, 0, w, w * 27 / 40);
                CHECK(v->checkSizeConstraint(&q) == kResultTrue, "checkSizeConstraint");
                ViewRect q2 = q;
                v->checkSizeConstraint(&q2);
                CHECK(q2.right == q.right && q2.bottom == q.bottom, "constrained size is not stable");
                win.resize(q.getWidth(), q.getHeight());
                CHECK(v->onSize(&q) == kResultOk, "onSize");
                loop.run(0.04);
                ViewRect g;
                v->getSize(&g);
                win.child(cw, ch);
                CHECK(g.getWidth() == q.getWidth() && g.getHeight() == q.getHeight(), "asked %dx%d, view says %dx%d", q.getWidth(), q.getHeight(), g.getWidth(), g.getHeight());
                CHECK(cw == q.getWidth() && ch == q.getHeight(), "asked %dx%d, window is %dx%d", q.getWidth(), q.getHeight(), cw, ch);
            }
            CHECK(dragSomething(win, loop, a, 1.f), "dragging a knob at another size sends no edits");
            ViewRect odd(0, 0, 951, 700); // host that ignores the constraint: must fit inside
            v->onSize(&odd);
            loop.run(0.03);
            win.child(cw, ch);
            CHECK(cw <= 951 && ch <= 700 && cw >= 800, "free size 951x700 gives %dx%d", cw, ch);
            ViewRect back(0, 0, W0, H0);
            v->onSize(&back);
            win.resize(W0, H0);
        }
        if (k == 2) { // display scaling
            IPlugViewContentScaleSupport* cs = nullptr;
            CHECK(v->queryInterface(IPlugViewContentScaleSupport_iid, (void**)&cs) == kResultOk && cs, "content scale support");
            if (cs) {
                const int n0 = f.resizes;
                cs->setContentScaleFactor(1.5f);
                loop.run(0.03);
                ViewRect g;
                v->getSize(&g);
                win.child(cw, ch);
                CHECK(cw == g.getWidth() && ch == g.getHeight(), "after scaling: view %d, window %d", g.getWidth(), cw);
                std::printf("  content scale 1.5: %dx%d (%d resize requests)\n", g.getWidth(), g.getHeight(), f.resizes - n0);
                f.callOnSize = false;
                cs->setContentScaleFactor(1.0f);
                loop.run(0.03);
                v->getSize(&g);
                win.child(cw, ch);
                CHECK(g.getWidth() == W0 && cw == W0, "back to scale 1: view %d, window %d", g.getWidth(), cw);
                cs->release();
            }
        }
        CHECK(v->removed() == kResultOk, "removed");
        CHECK(!win.child(cw, ch), "editor window left behind");
        CHECK(loop.registered() == 0, "run loop handlers left behind");
        CHECK(loop.refCount() == 1, "run loop reference leaked");
        v->setFrame(nullptr);
        CHECK(f.refs == 1, "frame reference leaked");
    }
    { // the host restores a window size before attaching
        IPlugView* q = b.e->createView(ViewType::kEditor);
        ViewRect want(0, 0, 1200, 810), g;
        q->onSize(&want);
        q->getSize(&g);
        HostWin w3(1200, 810);
        CHECK(g.getWidth() == 1200, "size set before attaching is ignored (%d)", g.getWidth());
        CHECK(q->attached(w3.handle(), type) == kResultOk && w3.child(cw, ch) && cw == 1200 && ch == 810, "opened at %dx%d instead of 1200x810", cw, ch);
        q->removed();
        CHECK(q->release() == 0, "view still referenced");
        IPlugView* q2 = b.e->createView(ViewType::kEditor); // back to the default for the tests below
        ViewRect def(0, 0, W0, H0);
        q2->onSize(&def);
        q2->release();
    }
    { // a host without a run loop, and closing without removed()
        IPlugView* q = b.e->createView(ViewType::kEditor);
        HostWin w2(W0, H0);
        Frame f;
        f.win = &w2;
        q->setFrame(&f);
        CHECK(q->attached(w2.handle(), type) == kResultOk, "attached without a run loop");
        CHECK(w2.child(cw, ch), "no window without a run loop");
        q->setFrame(nullptr);
        CHECK(q->release() == 0, "view still referenced");
        CHECK(!w2.child(cw, ch), "window left behind after release");
    }
    { // two editors at once: two instances, and two views of one instance
        IPlugView* q[3] = {v, b.e->createView(ViewType::kEditor), a.e->createView(ViewType::kEditor)};
        std::vector<std::unique_ptr<HostWin>> w;
        Frame f[3];
        for (int i = 0; i < 3; ++i) {
            w.emplace_back(new HostWin(W0, H0));
            f[i].win = w.back().get();
            f[i].loop = &loop;
            q[i]->setFrame(&f[i]);
            CHECK(q[i]->attached(w.back()->handle(), type) == kResultOk, "editor %d of 3", i);
        }
        loop.run(0.2);
        q[1]->removed();
        loop.run(0.1);
        CHECK(w[0]->child(cw, ch) && w[2]->child(cw, ch), "closing one editor closed another");
        q[0]->removed();
        q[2]->removed();
        for (int i = 0; i < 3; ++i) q[i]->setFrame(nullptr);
        CHECK(q[1]->release() == 0 && q[2]->release() == 0, "views still referenced");
    }
    CHECK(v->release() == 0, "view still referenced");
    CHECK(a.e->createView("other") == nullptr, "unknown view type");
    std::printf("  20 x open/close, slowest open %.0f ms, edits: %d begin / %d perform / %d end\n", openMs, (int)a.h.begins, (int)a.h.edits, (int)a.h.ends);
    a.activate(false);
}

static void secInstances() {
    const size_t N = 48000;
    const std::vector<float> s = noise(N, 77);
    std::vector<float> ref, refR, o[3][2];
    auto job = [&](std::vector<float>& l, std::vector<float>& r) {
        Plug a;
        a.start(48000, 128);
        a.run(s, s, l, r, 128, [&](size_t k, int n, Changes&, Events& ev) { if (a.synth) playChord(k, n, ev, 48000); });
        a.activate(false);
    };
    job(ref, refR);
    job(o[2][0], o[2][1]);
    std::thread t1([&] { job(o[0][0], o[0][1]); }), t2([&] { job(o[1][0], o[1][1]); });
    t1.join();
    t2.join();
    if (firstDiff(ref, o[2][0]) != N) { std::printf("  random start phases: only checked for clean output\n"); CHECK(finite(o[0][0].data(), N), "bad output"); return; }
    CHECK(firstDiff(ref, o[0][0]) == N && firstDiff(ref, o[1][0]) == N, "two instances in two threads disturb each other");
}

static void secThreads() {
    for (int hostile = 0; hostile < 2; ++hostile) { // 1: the host re-configures without stopping the audio thread
        Plug a, donor;
        std::vector<std::vector<uint8_t>> states;
        for (unsigned k = 0; k < 8; ++k) { randomize(donor, 100 + k); states.push_back(donor.state()); }
        a.start(48000, 256);
        std::atomic<bool> stop{false}, bad{false};
        std::atomic<int> blocks{0}, running{0}; // running: number of the block the audio thread is in, 0 = none
        double longest = 0;
        std::thread audio([&] {
            const std::vector<float> s = noise(48000, 8);
            std::vector<float> l(256), r(256);
            std::mt19937 rng(1);
            size_t k = 0;
            while (!stop) {
                std::copy(s.begin() + (long)(k % 40000), s.begin() + (long)(k % 40000 + 256), l.begin());
                r = l;
                float* io[2] = {l.data(), r.data()};
                Changes pc;
                Events ev;
                if (a.synth) playChord(k, 256, ev, 48000);
                if (rng() % 4 == 0) pc.set((ParamID)(rng() % (unsigned)a.nCore), (int)(rng() % 256), (rng() % 1000) / 999.0);
                running = blocks + 1;
                const double t1 = nowS();
                a.raw(io, a.synth ? 0 : 2, io, 2, 256, &pc, &ev);
                longest = std::max(longest, nowS() - t1);
                running = 0;
                if (!finite(l.data(), 256) || !finite(r.data(), 256)) bad = true;
                k += 256;
                ++blocks;
            }
        });
        std::mt19937 rng(2);
        IPlugView* v = nullptr;
        Loop loop;
        std::unique_ptr<HostWin> win;
        Frame f;
        if (gGui && guiAvailable() && !hostile) {
            v = a.e->createView(ViewType::kEditor);
            win.reset(new HostWin(800, 540));
            f.win = win.get();
            f.loop = &loop;
            v->setFrame(&f);
            v->attached(win->handle(), sizeof(void*) && v->isPlatformTypeSupported(kPlatformTypeHWND) == kResultTrue ? kPlatformTypeHWND : kPlatformTypeX11EmbedWindowID);
        }
        const double t0 = nowS();
        int ops = 0;
        double worst = 0;
        while (nowS() - t0 < gSeconds / 2) {
            const double t = nowS();
            switch (rng() % 6) {
            case 0: a.load(states[rng() % 8]); break;
            case 1: a.state(); break;
            case 2: { String128 s; a.e->getParamStringByValue((ParamID)(rng() % (unsigned)a.nCore), (rng() % 100) / 99.0, s); break; }
            case 3: if (a.bypass != kNoParamId) a.e->setParamNormalized(a.bypass, rng() % 2); break;
            default: a.e->setParamNormalized((ParamID)(rng() % (unsigned)a.nCore), (rng() % 100) / 99.0); break;
            }
            if (hostile && rng() % 40 == 0) {
                ProcessSetup s{kRealtime, kSample32, (int32)(64 << (rng() % 4)), rng() % 2 ? 48000.0 : 44100.0};
                const int block = running;
                CHECK(a.p->setupProcessing(s) == kResultOk, "setupProcessing while the audio runs");
                // it replaces buffers, so the block that was running must have ended (and has a moment to get back to the host)
                for (const double t1 = nowS(); block && running == block && nowS() - t1 < 0.25;) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                CHECK(!block || running != block, "setupProcessing did not wait for the running block");
                if (rng() % 2) CHECK(a.c->setActive(true) == kResultOk, "setActive while the audio runs");
            }
            worst = std::max(worst, nowS() - t);
            ++ops;
            if (v && ops % 200 == 0) loop.run(0.03);
            if (ops % 50 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        stop = true;
        audio.join();
        if (v) { v->removed(); v->setFrame(nullptr); v->release(); }
        CHECK(!bad, "%s: bad output while other threads change things", hostile ? "re-configuring host" : "GUI thread");
        CHECK(blocks > 20, "audio thread starved (%d blocks)", (int)blocks);
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
        const double limit = 20;
#else
        const double limit = 1.9; // parameter writes wait for a block 2 s at most
#endif
        CHECK(longest < limit, "a block took %.1f s: host and window have to wait for it", longest);
        std::printf("  %s: %d blocks, %d UI calls, slowest UI call %.1f ms, longest block %.1f ms\n", hostile ? "re-configuring host" : "normal host", (int)blocks, ops, worst * 1e3, longest * 1e3);
        a.activate(false);
    }
}

static void secCpu() {
    const size_t N = 48000 * 2;
    const std::vector<float> s = noise(N, 3);
    for (int k = 0; k < 2; ++k) {
        double best = 1e9;
        for (int rep = 0; rep < 3; ++rep) {
            Plug a;
            a.start(48000, 1024);
            std::vector<float> l, r;
            const double t0 = nowS();
            a.run(s, s, l, r, 1024, [&](size_t p, int n, Changes& pc, Events& ev) {
                if (a.synth) playChord(p, n, ev, 48000);
                if (k) for (int i = 0; i < a.nCore; ++i) { // a slow ramp on every continuous parameter
                    ParameterInfo pi;
                    a.e->getParameterInfo(i, pi);
                    if (pi.stepCount == 0) pc.set((ParamID)i, n - 1, 0.45 + 0.1 * (double)(p % 48000) / 48000);
                }
            });
            best = std::min(best, nowS() - t0);
            a.activate(false);
        }
        std::printf("  %s: %.2f %% of one core\n", k ? "ramps on all parameters" : "steady", 100 * best / 2);
    }
}

int main(int argc, char** argv) {
    std::string path, only;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "-s" && i + 1 < argc) only = std::string(",") + argv[++i] + ",";
        else if (a == "--no-gui") gGui = false;
        else if (a == "--seconds" && i + 1 < argc) gSeconds = std::atof(argv[++i]);
        else if (path.empty()) path = a;
    }
    if (path.empty()) { std::printf("usage: vst3check plugin.vst3 [-s section,...] [--no-gui] [--seconds N]\n"); return 2; }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    // neither depend on nor touch the user's own GUI settings
#if defined(_WIN32)
    SetEnvironmentVariableA("APPDATA", "Z:\\zvelta-check-no-settings");
#else
    setenv("XDG_CONFIG_HOME", "/nonexistent/zvelta-check", 1);
#endif
    if (!gMod.load(path)) return 1;
    PClassInfo ci;
    IPluginFactory2* f2 = nullptr;
    if (gMod.f->getClassInfo(0, &ci) != kResultOk) { std::printf("FAIL getClassInfo\n"); return 1; }
    std::memcpy(gMod.cid, ci.cid, 16);
    gMod.name = ci.name;
    if (gMod.f->queryInterface(IPluginFactory2_iid, (void**)&f2) == kResultOk && f2) {
        PClassInfo2 c2;
        if (f2->getClassInfo2(0, &c2) == kResultOk) gMod.sub = std::string(c2.subCategories) + ", version " + c2.version + ", by " + c2.vendor;
        f2->release();
    }
    std::printf("vst3check %s\n", gMod.name.c_str());
    const struct { const char* name; void (*fn)(); } sections[] = {
        {"factory", secFactory}, {"params", secParams}, {"state", secState}, {"blocks", secBlocks}, {"rates", secRates},
        {"buffers", secBuffers}, {"automation", secAutomation}, {"midi", secMidi}, {"bypass", secBypass},
        {"silence", secSilence}, {"gui", secGui}, {"instances", secInstances}, {"threads", secThreads}, {"cpu", secCpu}};
    for (const auto& s : sections) {
        if (!only.empty() && only.find(std::string(",") + s.name + ",") == std::string::npos) continue;
        const int f0 = gFailures;
        const double t0 = nowS();
        std::printf("[%s]\n", s.name);
        s.fn();
        std::printf("[%s] %s (%.1f s)\n", s.name, gFailures == f0 ? "ok" : "FAILED", nowS() - t0);
    }
    gMod.unload();
    std::printf("vst3check %s: %s (%d checks, %d failures)\n", gMod.name.c_str(), gFailures ? "FAIL" : "PASS", (int)gChecks, (int)gFailures);
    return gFailures ? 1 : 0;
}
