// GUI check for one plugin: links the plugin's core directly, no host needed. Same tool on Windows and Linux.
//   guicheck_<Name> logic            toolkit behaviour without a window (undo, A/B, browser, wheel, scales ...)
//   guicheck_<Name> window           a real child window driven with real input (posted messages / XTest: moves the mouse pointer)
//   guicheck_<Name> bench            render cost per frame
//   guicheck_<Name> shots <folder>   screenshots (BMP): idle, tooltip, browser, panel, all scales, power-on
// Exit code = number of failed checks. User settings are redirected (logic/window use the current folder).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include "../../common/gui/pixel_gui.h"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {
int gFails = 0, gChecks = 0;
void check(bool ok, const char* what) {
    ++gChecks;
    if (!ok) ++gFails;
    std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

// counts gestures and watches that every begin has its end
struct Host : HostLink {
    int begins = 0, ends = 0, sets = 0, badSets = 0;
    std::vector<int> open;
    explicit Host(int n) : open((size_t)n) {}
    void beginEdit(int p) override { ++begins; ++open[(size_t)p]; }
    void performEdit(int p, float) override { ++sets; if (open[(size_t)p] != 1) ++badSets; }
    void endEdit(int p) override { ++ends; --open[(size_t)p]; }
    bool balanced() const { for (int o : open) if (o) return false; return begins == ends && !badSets; }
};

struct Rig {
    std::unique_ptr<PluginCore> core;
    std::unique_ptr<Host> host;
    std::unique_ptr<gui::Editor> ed;
    Rig() : core(createPluginCore()) {
        host.reset(new Host(core->numParams()));
        core->host = host.get();
        core->prepare(48000.0, 512);
        ed.reset(core->createEditor());
    }
    ~Rig() { ed.reset(); core->host = nullptr; }
    void play(int blocks) { // something for the scopes and meters
        std::vector<float> l(512), r(512);
        const bool inst = pluginDescriptor().isInstrument;
        static long long n = 0;
        for (int b = 0; b < blocks; ++b) {
            for (int i = 0; i < 512; ++i, ++n) {
                const double t = (double)n / 48000.0;
                l[(size_t)i] = r[(size_t)i] = inst ? 0.f : (float)(0.3 * std::sin(6.2832 * 82.4 * t) + 0.12 * std::sin(6.2832 * 247.0 * t) + 0.06 * std::sin(6.2832 * 990.0 * t));
            }
            const MidiEvent on[3] = {{0, 0x90, 45, 100, 0}, {0, 0x90, 52, 100, 0}, {0, 0x90, 57, 100, 0}};
            core->setMidi(on, inst && b == 0 ? 3 : 0);
            const float* in[2] = {l.data(), r.data()};
            float* out[2] = {l.data(), r.data()};
            core->process(in, out, 512);
        }
        core->setMidi(nullptr, 0);
    }
    int sliderKnob() const { // a continuous knob
        for (size_t i = 0; i < ed->knobs().size(); ++i)
            if (ed->knobs()[i].size != gui::KnobSize::Button && core->info(ed->knobs()[i].param).stepCount == 0) return (int)i;
        return 0;
    }
    bool same(const std::vector<float>& v) const { for (size_t i = 0; i < v.size(); ++i) if (std::fabs(v[i] - core->param((int)i)) > 1e-5f) return false; return true; }
    std::vector<float> all() const { std::vector<float> v; for (int i = 0; i < core->numParams(); ++i) v.push_back(core->param(i)); return v; }
};
int cx(const gui::Rect& r) { return (r.x0 + r.x1) / 2; }
int cy(const gui::Rect& r) { return (r.y0 + r.y1) / 2; }

bool writeBmp(const std::string& path, const uint32_t* px, int w, int h) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const uint32_t size = (uint32_t)w * h * 4;
    uint8_t hd[54] = {'B', 'M'};
    auto put = [&](int at, uint32_t v) { for (int k = 0; k < 4; ++k) hd[at + k] = (uint8_t)(v >> (8 * k)); };
    put(2, 54 + size); put(10, 54); put(14, 40); put(18, (uint32_t)w); put(22, (uint32_t)-h);
    hd[26] = 1; hd[28] = 32;
    put(34, size);
    std::fwrite(hd, 1, 54, f);
    std::fwrite(px, 4, (size_t)w * h, f);
    std::fclose(f);
    return true;
}
bool shot(gui::Editor* e, const std::string& path) { const auto& px = e->renderFrame(); return writeBmp(path, px.data(), e->width(), e->height()); }

void useLocalSettings() {
#ifdef _WIN32
    char d[MAX_PATH];
    GetCurrentDirectoryA(sizeof d, d);
    SetEnvironmentVariableA("APPDATA", d);
#else
    char d[4096];
    if (getcwd(d, sizeof d)) setenv("XDG_CONFIG_HOME", d, 1);
#endif
}

// ---------------------------------------------------------------- behaviour without a window
void logic() {
    Rig g;
    gui::Editor* e = g.ed.get();
    e->renderFrame();
    const int k = g.sliderKnob(), p = e->knobs()[(size_t)k].param;
    const int kx = e->knobs()[(size_t)k].cx, ky = e->knobs()[(size_t)k].cy;

    std::printf("scales\n");
    for (float s : {1.f, 1.5f, 2.f, 2.5f, 3.f, 4.f}) {
        e->setScale(s);
        const auto& px = e->renderFrame();
        const std::vector<uint32_t> once = px;
        int bright = 0;
        for (uint32_t v : px) bright += v != 0;
        if (e->width() != (int)(400 * s) || e->height() != (int)(270 * s) || (int)px.size() != e->width() * e->height() || bright < 1000) check(false, "size or content wrong");
        // the incremental path must give the picture a full repaint gives
        e->simulateHover(kx, ky, true);
        e->renderFrame();
        e->simulateMove(395, 100);
        e->simulateTicks(60);
        std::vector<uint32_t> inc = e->renderFrame();
        const bool still = inc == e->renderFrame(); // some displays move with every paint
        e->setScale(s == 1.f ? 2.f : 1.f);
        e->setScale(s);
        const auto& full = e->renderFrame();
        size_t diff = 0;
        for (size_t i = 0; i < full.size(); ++i) diff += full[i] != inc[i];
        char t[80];
        std::snprintf(t, sizeof t, "%.1fx: incremental repaint == full repaint (%d px differ%s)", s, (int)diff, still ? "" : ", moving display");
        check(still ? diff == 0 : diff < full.size() / 100, t);
    }
    e->setScale(2.f);
    e->resizeTo(1199, 2000);
    check(e->scale() == 2.5f, "resizeTo picks the largest scale that fits");
    e->resizeTo(10, 10);
    check(e->scale() == 1.f, "resizeTo never goes below 1x");
    e->setScale(2.f);
    int w = 830, h = 530;
    gui::constrainSize(w, h);
    check(w == 800 && h == 540, "constrainSize snaps");

    std::printf("knobs\n");
    g.core->setParam(p, 0.5f);
    e->simulatePress(kx, ky);
    e->simulateMove(kx, ky - 20);                       // 40 output px * 0.004
    const float a = g.core->param(p);
    e->simulateMove(kx, ky - 20, gui::kModShift);       // Shift alone must not move anything
    const float b = g.core->param(p);
    e->simulateMove(kx, ky - 30, gui::kModShift);
    const float c = g.core->param(p);
    e->simulateMove(kx, ky - 30);
    const float d = g.core->param(p);
    e->simulateRelease();
    check(a > 0.55f && a == b && c > b && c - b < 0.03f && c == d, "Shift during a drag: fine, no jump");
    check(g.host->balanced() && g.host->begins == 1, "drag is one gesture");
    e->undo();
    check(std::fabs(g.core->param(p) - 0.5f) < 1e-5f, "undo restores the value before the drag");
    e->redo();
    check(std::fabs(g.core->param(p) - d) < 1e-5f, "redo");
    e->simulateRightClick(kx, ky);
    check(std::fabs(g.core->param(p) - g.core->resetValue(p)) < 1e-5f, "right-click resets");
    g.core->setParam(p, 0.3f);
    e->simulatePress(kx, ky);
    e->simulateRelease();
    e->simulatePress(kx, ky, 0, true);
    e->simulateRelease();
    check(std::fabs(g.core->param(p) - g.core->resetValue(p)) < 1e-5f, "double-click resets");
    g.core->setParam(p, 0.5f);
    e->simulateWheel(kx, ky, 2.f);
    check(std::fabs(g.core->param(p) - 0.55f) < 1e-4f && g.host->balanced(), "wheel");
    for (const auto& q : e->knobs()) { // one notch moves a selector to its next entry, however fine the host's grid is
        if (g.core->info(q.param).stepCount == 0 || q.size == gui::KnobSize::Button) continue;
        char a[64], b[64];
        g.core->displayText(q.param, a, sizeof a);
        const float was = g.core->param(q.param);
        e->simulateWheel(q.cx, q.cy, was < 0.5f ? 1.f : -1.f);
        g.core->displayText(q.param, b, sizeof b);
        check(std::strcmp(a, b) != 0, (std::string(g.core->info(q.param).name) + ": one notch goes from " + a + " to " + b).c_str());
        g.core->setParam(q.param, was);
    }
    for (const auto& q : e->knobs()) {
        if (q.size == gui::KnobSize::Button && !q.momentary) {
            const float was = g.core->param(q.param);
            e->simulatePress(q.cx, q.cy);
            e->simulateRelease();
            const bool one = g.core->param(q.param) != was;
            e->simulatePress(q.cx, q.cy, 0, true); // the second press of a fast double click
            e->simulateRelease();
            check(one && g.core->param(q.param) == was, "button toggles on every press");
            break;
        }
    }

    std::printf("presets\n");
    const int n = g.core->numPrograms();
    e->renderFrame();
    if (!g.core->programCategory(0) || std::strcmp(pluginDescriptor().name, "Patina")) {
        e->simulatePress(cx(gui::layout::kPreset), cy(gui::layout::kPreset));
        e->simulateRelease();
        check(e->browserOpen(), "click on the preset name opens the browser");
    }
    if (!e->browserOpen()) e->openBrowser();
    e->renderFrame();
    { // the wheel on the selector: down = the next preset, one per notch, no wrapping, one undo step per turn
        const int sx = cx(gui::layout::kPreset), sy = cy(gui::layout::kPreset), from = g.core->currentProgram();
        g.core->guiProgram(0);
        const std::vector<float> first = g.all();
        int wrong = 0;
        for (int q = 1; q < n; ++q) { e->simulateWheel(sx, sy, -1.f); wrong += g.core->currentProgram() != q; }
        e->simulateWheel(sx, sy, -1.f);
        check(!wrong && g.core->currentProgram() == n - 1, "one notch on the selector = the next preset, up to the last one");
        for (int q = n - 2; q >= 0; --q) { e->simulateWheel(sx, sy, 1.f); wrong += g.core->currentProgram() != q; }
        e->simulateWheel(sx, sy, 1.f);
        check(!wrong && g.core->currentProgram() == 0, "and back");
        if (n > 3) {
            g.core->guiProgram(0);
            e->simulateWheel(sx, sy, -3.f);
            const bool third = g.core->currentProgram() == 3;
            e->undo();
            check(third && g.core->currentProgram() == 0 && g.same(first), "three notches at once, one undo");
        }
        g.core->guiProgram(from);
        e->renderFrame();
    }
    // every preset must be reachable: in its category, or by scrolling ALL
    int reached = 0;
    for (int q = 0; q < n; ++q) {
        gui::Rect r = e->browserRow(q);
        if (r.x1 < r.x0) { // step to it with the core, the browser follows
            g.core->guiProgram(q);
            e->renderFrame();
            r = e->browserRow(q);
        }
        reached += r.x1 > r.x0 && r.x0 >= 24 && r.x1 <= 375 && r.y1 < 262;
    }
    check(reached == n, "every preset has a row");
    g.core->guiProgram(0);
    e->renderFrame();
    const int other = n > 1 ? 1 : 0;
    const std::vector<float> before = g.all();
    const gui::Rect r1 = e->browserRow(other);
    if (r1.x1 > r1.x0) {
        e->simulatePress(cx(r1), cy(r1));
        e->simulateRelease();
        check(g.core->currentProgram() == other && e->browserOpen(), "click loads and the browser stays open");
        e->undo();
        check(g.same(before) && g.core->currentProgram() == 0, "undo of a preset change");
        e->redo();
        check(g.core->currentProgram() == other, "redo of a preset change");
    }
    e->simulatePress(5, 200);
    check(!e->browserOpen(), "click outside closes");
    check(g.host->balanced(), "preset gestures are balanced");

    std::printf("panel\n");
    e->renderFrame();
    e->simulatePress(cx(gui::kMarkBox), cy(gui::kMarkBox));
    check(e->panelOpen(), "click on the mark opens the panel");
    auto press = [&](gui::Editor::PanelItem i) { const gui::Rect r = e->panelItem(i); e->simulatePress(cx(r), cy(r)); e->simulateRelease(); };
    const std::vector<float> setA = g.all();
    press(gui::Editor::kPanelB);
    check(g.same(setA), "B starts as a copy of A");
    g.core->setParam(p, g.core->param(p) > 0.5f ? 0.1f : 0.9f);
    const std::vector<float> setB = g.all();
    press(gui::Editor::kPanelA);
    check(g.same(setA), "A is back");
    press(gui::Editor::kPanelB);
    check(g.same(setB), "B is back");
    press(gui::Editor::kPanelCopy);
    press(gui::Editor::kPanelA);
    check(g.same(setB), "copy B to A");
    if (e->canRandomize()) {
        const std::vector<float> was = g.all();
        press(gui::Editor::kPanelRandomize);
        int moved = 0, forbidden = 0;
        for (int i = 0; i < g.core->numParams(); ++i) {
            const bool m = std::fabs(was[(size_t)i] - g.core->param(i)) > 1e-6f;
            moved += m;
            const std::string nm = g.core->info(i).name;
            forbidden += m && (g.core->info(i).stepCount > 0 || nm == "Output" || nm == "Volume" || std::fabs(was[(size_t)i] - g.core->param(i)) > 0.301f);
        }
        check(moved >= 2 && !forbidden, "randomize moves sound knobs only, a little");
        press(gui::Editor::kPanelUndo);
        check(g.same(was), "undo of randomize");
    } else {
        check(e->panelItem(gui::Editor::kPanelRandomize).x1 < 0, "no randomize on a small plugin");
    }
    press(gui::Editor::kPanelReset);
    e->renderFrame();
    check(g.host->balanced(), "panel gestures are balanced");
    press(gui::Editor::kPanelSize300);
    check(e->scale() == 3.f && gui::preferredScale() == 3.f, "size button");
    int sw = 800, sh = 540;
    gui::scaledSize(sw, sh);
    check(sw == 1200 && sh == 810, "scaledSize follows the choice");
    press(gui::Editor::kPanelAnimOff);
    check(!gui::animationEnabled(), "animation off is saved");
    press(gui::Editor::kPanelAnimOn);
    press(gui::Editor::kPanelSize200);
    press(gui::Editor::kPanelClose);
    check(!e->panelOpen() && gui::preferredScale() == 2.f, "close");

    std::printf("tooltips\n");
    e->simulateHover(cx(gui::kMarkBox), cy(gui::kMarkBox));
    const std::vector<uint32_t> tip = e->renderFrame();
    e->simulateMove(395, 100);
    e->simulateTicks(1);
    const auto& no = e->renderFrame();
    size_t diff = 0;
    for (size_t i = 0; i < no.size(); ++i) diff += no[i] != tip[i];
    check(diff > 8000, "the mark explains itself");
}

// ---------------------------------------------------------------- render cost
void bench() {
    Rig g;
    gui::Editor* e = g.ed.get();
    g.play(40);
    std::printf("%-10s", pluginDescriptor().name);
    for (float s : {1.f, 1.5f, 2.f, 2.5f, 3.f, 4.f}) {
        e->setScale(s);
        double best = 1e9, sum = 0;
        for (int rep = 0; rep < 12; ++rep) {
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < 10; ++i) { e->simulateTicks(1); e->renderFrame(); }
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 10;
            best = std::min(best, ms);
            sum += ms;
        }
        std::printf("  %.1fx %.2f", s, best);
    }
    // everything changes: what an animated CRT plus overlays costs at 2x
    e->setScale(2.f);
    double best = 1e9;
    for (int rep = 0; rep < 60; ++rep) {
        e->setScale(1.f);
        e->setScale(2.f);
        const auto t0 = std::chrono::steady_clock::now();
        e->renderFrame();
        best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    std::printf("  full 2x %.2f ms\n", best);
}

// ---------------------------------------------------------------- screenshots
void shots(const std::string& dir) {
    const std::string base = dir + "/" + pluginDescriptor().name + "_";
    Rig g;
    gui::Editor* e = g.ed.get();
    g.play(60);
    for (int i = 0; i < 20; ++i) { g.play(2); e->simulateTicks(1); e->renderFrame(); }
    shot(e, base + "idle.bmp");
    const auto& k = e->knobs()[(size_t)g.sliderKnob()];
    e->simulateHover(k.cx, k.cy);
    shot(e, base + "tip.bmp");
    e->simulateMove(395, 100);
    e->openBrowser();
    if (g.core->numPrograms() > 3) { const gui::Rect r = e->browserRow(3); if (r.x1 > r.x0) e->simulateMove(cx(r), cy(r)); }
    shot(e, base + "browser.bmp");
    e->simulateWheel(40, 60, 99.f); // ALL
    shot(e, base + "all.bmp");
    e->setScale(1.5f);
    shot(e, base + "all_x150.bmp");
    e->openPanel();
    shot(e, base + "panel_x150.bmp");
    e->setScale(3.f);
    shot(e, base + "panel_x300.bmp");
    e->setScale(2.f);
    e->openPanel();
    const gui::Rect u = e->panelItem(gui::Editor::kPanelCopy);
    e->simulateMove(cx(u), cy(u));
    shot(e, base + "panel.bmp");
    e->closeOverlay();
    e->simulateMove(395, 100);
    for (float s : {1.f, 1.5f, 2.5f, 3.f, 4.f}) {
        e->setScale(s);
        char t[32];
        std::snprintf(t, sizeof t, "x%d.bmp", (int)(s * 100));
        shot(e, base + t);
    }
}

// ---------------------------------------------------------------- a real window
struct Wrapper : gui::EditorHost { // what a plugin wrapper does
    gui::Editor* e = nullptr;
    bool allow = true;
    std::unique_ptr<gui::Editor>* kill = nullptr; // a host that rebuilds the editor instead of resizing it
    int asked = 0;
#ifdef _WIN32
    HWND top = nullptr;
#else
    Display* d = nullptr;
    Window top = 0;
#endif
    bool requestResize(int w, int h) override {
        ++asked;
        if (kill) { kill->reset(); return true; }
        if (!allow) return false;
#ifdef _WIN32
        SetWindowPos(top, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
#else
        XResizeWindow(d, top, (unsigned)w, (unsigned)h);
        XSync(d, False);
#endif
        e->resizeTo(w, h);
        return true;
    }
};

#ifdef _WIN32
struct Screen {
    Wrapper w;
    HWND child = nullptr;
    Rig* g = nullptr;
    static int& passedOn() { static int n = 0; return n; } // wheel messages the editor left to the host's window
    static LRESULT CALLBACK parentProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
        passedOn() += m == WM_MOUSEWHEEL;
        return DefWindowProcA(h, m, wp, lp);
    }
    explicit Screen(Rig& rig) : g(&rig) {
        w.e = rig.ed.get();
        // far off-screen, never activated
        w.top = CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, "STATIC", "guicheck", WS_POPUP, -4000, -4000, 800, 540, nullptr, nullptr, nullptr, nullptr);
        SetWindowLongPtrA(w.top, GWLP_WNDPROC, (LONG_PTR)&parentProc);
        ShowWindow(w.top, SW_SHOWNOACTIVATE);
    }
    ~Screen() { if (w.top) DestroyWindow(w.top); }
    void* parent() { return (void*)w.top; }
    void run(int ms) {
        const DWORD t0 = GetTickCount();
        MSG m;
        while ((int)(GetTickCount() - t0) < ms) {
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
            Sleep(2);
        }
    }
    LPARAM at(int x, int y) { const float s = w.e->scale(); return MAKELPARAM((int)(x * s + s / 2), (int)(y * s + s / 2)); }
    void find() { child = GetWindow(w.top, GW_CHILD); }
    void move(int x, int y, bool held = false) { PostMessageA(child, WM_MOUSEMOVE, held ? MK_LBUTTON : 0, at(x, y)); run(40); }
    void down(int x, int y) { PostMessageA(child, WM_LBUTTONDOWN, MK_LBUTTON, at(x, y)); run(20); }
    void up(int x, int y) { PostMessageA(child, WM_LBUTTONUP, 0, at(x, y)); run(20); }
    void click(int x, int y) { down(x, y); up(x, y); }
    void dbl(int x, int y) { click(x, y); PostMessageA(child, WM_LBUTTONDBLCLK, MK_LBUTTON, at(x, y)); up(x, y); }
    void right(int x, int y) { PostMessageA(child, WM_RBUTTONDOWN, MK_RBUTTON, at(x, y)); PostMessageA(child, WM_RBUTTONUP, 0, at(x, y)); run(20); }
    void wheel(int x, int y, int n) {
        POINT p = {(LONG)(x * w.e->scale()), (LONG)(y * w.e->scale())};
        ClientToScreen(child, &p);
        PostMessageA(child, WM_MOUSEWHEEL, MAKEWPARAM(0, n * WHEEL_DELTA), MAKELPARAM(p.x, p.y));
        run(20);
    }
    bool childSize(int& cw, int& ch) { RECT r; if (!GetClientRect(child, &r)) return false; cw = r.right; ch = r.bottom; return true; }
    bool childGone() { return !IsWindow(child); }
    void killParent() { DestroyWindow(w.top); w.top = nullptr; run(20); }
    std::vector<uint32_t> grab(int W, int H) { // what the window really shows
        std::vector<uint32_t> px((size_t)W * H);
        HDC dc = GetDC(nullptr), mem = CreateCompatibleDC(dc);
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ old = SelectObject(mem, bm);
        PrintWindow(child, mem, 2 /* PW_RENDERFULLCONTENT */);
        GdiFlush();
        std::memcpy(px.data(), bits, px.size() * 4);
        SelectObject(mem, old);
        DeleteObject(bm); DeleteDC(mem); ReleaseDC(nullptr, dc);
        for (uint32_t& v : px) v &= 0xFFFFFF;
        return px;
    }
};
#else
struct Screen {
    Wrapper w;
    Rig* g = nullptr;
    Window child = 0;
    int ox = 40, oy = 30;
    explicit Screen(Rig& rig) : g(&rig) {
        w.e = rig.ed.get();
        w.d = XOpenDisplay(nullptr);
        if (!w.d) { std::printf("no X display\n"); std::exit(99); }
        w.top = XCreateSimpleWindow(w.d, DefaultRootWindow(w.d), ox, oy, 800, 540, 0, 0, 0x202020);
        XSetWindowAttributes a;
        a.override_redirect = True;
        XChangeWindowAttributes(w.d, w.top, CWOverrideRedirect, &a);
        XMapRaised(w.d, w.top);
        XSync(w.d, False);
    }
    ~Screen() { XCloseDisplay(w.d); }
    void* parent() { return (void*)(uintptr_t)w.top; }
    void run(int ms) { // a host with a 33 ms timer that also watches the descriptor
        for (int t = 0; t < ms; t += 5) {
            usleep(5000);
            if (w.kill && !*w.kill) return;
            if (w.e->pollFd() >= 0) w.e->onFdReadable();
            if ((tick_ += 5) >= 33) { tick_ = 0; w.e->onTick(); }
        }
    }
    int tick_ = 0;
    void find() {
        Window r, p, *ch = nullptr;
        unsigned n = 0;
        XQueryTree(w.d, w.top, &r, &p, &ch, &n);
        child = n ? ch[0] : 0;
        if (ch) XFree(ch);
    }
    void to(int x, int y) { const float s = w.e->scale(); XTestFakeMotionEvent(w.d, -1, ox + (int)(x * s + s / 2), oy + (int)(y * s + s / 2), 0); XFlush(w.d); }
    void button(unsigned b, bool on) { XTestFakeButtonEvent(w.d, b, on, 0); XFlush(w.d); }
    void move(int x, int y, bool = false) { to(x, y); run(40); }
    void down(int x, int y) { to(x, y); button(1, true); run(20); }
    void up(int x, int y) { to(x, y); run(10); button(1, false); run(20); }
    void click(int x, int y) { down(x, y); up(x, y); }
    void dbl(int x, int y) { click(x, y); click(x, y); }
    void right(int x, int y) { to(x, y); button(3, true); button(3, false); run(20); }
    void wheel(int x, int y, int n) { to(x, y); for (int i = 0; i < std::abs(n); ++i) { button(n > 0 ? 4 : 5, true); button(n > 0 ? 4 : 5, false); } run(30); }
    bool childSize(int& cw, int& ch) { XWindowAttributes a; if (!XGetWindowAttributes(w.d, child, &a)) return false; cw = a.width; ch = a.height; return true; }
    bool childGone() { Window c = child; find(); const bool gone = child == 0; child = c; return gone; }
    void killParent() { XDestroyWindow(w.d, w.top); XSync(w.d, False); run(60); }
    std::vector<uint32_t> grab(int W, int H) {
        std::vector<uint32_t> px((size_t)W * H);
        XSync(w.d, False);
        XImage* im = XGetImage(w.d, w.top, 0, 0, (unsigned)W, (unsigned)H, AllPlanes, ZPixmap);
        if (!im) return px;
        const Visual* v = DefaultVisual(w.d, DefaultScreen(w.d));
        auto chan = [](unsigned long p, unsigned long mask) { // one colour channel as 0..255
            const int sh = __builtin_ctzl(mask), bits = __builtin_popcountl(mask);
            return (uint32_t)(((p & mask) >> sh) << 8 >> bits);
        };
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const unsigned long p = XGetPixel(im, x, y);
                px[(size_t)y * W + x] = chan(p, v->red_mask) << 16 | chan(p, v->green_mask) << 8 | chan(p, v->blue_mask);
            }
        XDestroyImage(im);
        return px;
    }
};
#endif

// The window must show what the editor rendered. Waits for a quiet moment: the picture may move in between.
bool shows(Screen& s, Rig& g) {
    for (int tries = 0; tries < 8; ++tries) {
        s.run(40);
        const int W = g.ed->width(), H = g.ed->height();
        const std::vector<uint32_t> got = s.grab(W, H);
        const std::vector<uint32_t>& want = g.ed->renderFrame();
        size_t diff = 0;
        const int scopes = (int)(100 * g.ed->scale()) * W; // the display may have moved on, the panel must be equal (16-bit screens round)
        for (size_t i = 0; i < want.size(); ++i) diff += std::abs(gui::luma(got[i]) - gui::luma(want[i])) > ((int)i > scopes ? 8 : 90);
        if (diff * 100 < want.size()) return true;
        if (tries == 7) std::printf("       (%d of %d px differ)\n", (int)diff, (int)want.size());
    }
    return false;
}

void window(const std::string& dir) {
    gui::setPreferredScale(2.f);
    {
        Rig g;
        g.play(40);
        Screen s(g);
        gui::Editor* e = g.ed.get();
        e->setHost(&s.w);
        e->setScale(gui::preferredScale());
        check(e->open(s.parent()), "open");
        s.find();
        int cw = 0, ch = 0;
        check(s.childSize(cw, ch) && cw == 800 && ch == 540, "child window is 800 x 540");
        s.move(396, 100);
        s.run(120);
        if (!dir.empty()) shot(e, dir + "/" + pluginDescriptor().name + "_boot1.bmp");
        s.run(120);
        if (!dir.empty()) shot(e, dir + "/" + pluginDescriptor().name + "_boot2.bmp");
        s.run(1100);
        check(shows(s, g), "the window shows the rendered frame");

        const int k = g.sliderKnob(), p = e->knobs()[(size_t)k].param, x = e->knobs()[(size_t)k].cx, y = e->knobs()[(size_t)k].cy;
        g.core->setParam(p, 0.4f);
        s.down(x, y);
        s.move(x, y - 10, true);
        s.move(x, y - 25, true);
        s.up(x, y - 25);
        check(std::fabs(g.core->param(p) - 0.6f) < 0.01f && g.host->begins == 1 && g.host->balanced(), "drag 50 px = +0.2, one gesture");
        // leave the window while dragging
        s.down(x, y);
        s.move(x, -8, true);
        const float topped = g.core->param(p);
        s.up(x, -8);
        check(topped > 0.99f && g.host->balanced(), "the drag goes on outside the window");
        s.run(450); // not a double click
        s.dbl(x, y);
        check(std::fabs(g.core->param(p) - g.core->resetValue(p)) < 1e-5f, "double-click resets");
        g.core->setParam(p, 0.5f);
        s.right(x, y);
        check(std::fabs(g.core->param(p) - g.core->resetValue(p)) < 1e-5f, "right-click resets");
        g.core->setParam(p, 0.5f);
        g.host->begins = g.host->ends = 0;
        s.wheel(x, y, 1);
        s.wheel(x, y, 1);
        s.wheel(x, y, 1);
        s.run(600);
        check(std::fabs(g.core->param(p) - 0.575f) < 1e-3f && g.host->begins == 1 && g.host->balanced(), "three wheel notches = one gesture");

        { // the same through the window: wheel on the preset selector, wheel and right-click on the plugin's own controls
            const int sx = cx(gui::layout::kPreset), sy = cy(gui::layout::kPreset), from = g.core->currentProgram();
            g.core->guiProgram(0);
            g.host->begins = g.host->ends = 0;
            s.wheel(sx, sy, -1);
            const int one = g.core->currentProgram();
            s.wheel(sx, sy, 1);
            check(one == std::min(1, g.core->numPrograms() - 1) && g.core->currentProgram() == 0, "the wheel on the preset selector");
            s.run(600);
            check(g.host->balanced(), "its gestures are balanced");
            g.core->guiProgram(from);
            std::vector<int> seen;
            for (int qy = 0; qy < 270; ++qy)
                for (int qx = 0; qx < 400; ++qx) {
                    const int q = e->controlUnder(qx, qy);
                    if (q < 0 || std::find(seen.begin(), seen.end(), q) != seen.end()) continue;
                    seen.push_back(q);
                    const std::string name = g.core->info(q).name;
                    const float was = g.core->param(q);
                    s.wheel(qx + 1, qy + 1, 1);
                    const float up = g.core->param(q);
                    s.wheel(qx + 1, qy + 1, -1);
                    check(up != was || g.core->param(q) != up, (name + ": the wheel on its control").c_str());
                    const float reset = g.core->resetValue(q);
                    g.core->setParam(q, reset > 0.5f ? 0.f : 1.f);
                    s.right(qx + 1, qy + 1);
                    check(std::fabs(g.core->param(q) - reset) < 1e-5f, (name + ": right-click on its control resets").c_str());
                    g.core->setParam(q, was);
                }
            s.run(600);
#ifdef _WIN32
            check(Screen::passedOn() == 0, "the host gets none of these wheel messages");
            const std::vector<float> was = g.all();
            s.wheel(398, 268, 1);
            check(Screen::passedOn() == 1 && g.same(was), "a wheel message beside all controls goes to the host");
#endif
        }

        e->openBrowser();
        s.run(250);
        const int tgt = std::min(2, g.core->numPrograms() - 1);
        const gui::Rect r = e->browserRow(tgt);
        if (r.x1 > r.x0) {
            s.move(cx(r), cy(r));
            s.click(cx(r), cy(r));
            check(g.core->currentProgram() == tgt && e->browserOpen(), "browser: click loads, stays open");
        }
        if (!dir.empty()) shot(e, dir + "/" + pluginDescriptor().name + "_live_browser.bmp");
        check(shows(s, g), "browser is on the screen");
        s.wheel(200, 100, -2);
        s.run(450);
        s.click(6, 220);
        check(!e->browserOpen(), "browser closes on an outside click");

        s.click(cx(gui::kMarkBox), cy(gui::kMarkBox));
        check(e->panelOpen(), "mark opens the panel");
        s.run(900);
        if (!dir.empty()) shot(e, dir + "/" + pluginDescriptor().name + "_live_panel.bmp");
        auto item = [&](gui::Editor::PanelItem i) { const gui::Rect q = e->panelItem(i); s.click(cx(q), cy(q)); s.run(120); };
        item(gui::Editor::kPanelSize300);
        check(e->scale() == 3.f && s.childSize(cw, ch) && cw == 1200 && ch == 810 && s.w.asked == 1, "size 300 % through the host");
        check(shows(s, g), "3x is on the screen");
        s.w.allow = false;
        item(gui::Editor::kPanelSize100);
        check(e->scale() == 3.f && gui::preferredScale() == 1.f, "a host that refuses: size kept, choice saved");
        s.w.allow = true;
        item(gui::Editor::kPanelSize200);
        check(e->scale() == 2.f && s.childSize(cw, ch) && cw == 800, "back to 200 %");
        item(gui::Editor::kPanelClose);

        // close in the middle of a drag
        s.run(450);
        s.down(x, y);
        s.move(x, y - 5, true);
        e->close();
        check(g.host->balanced(), "closing mid-drag ends the gesture");
        s.up(x, y);
        check(s.childGone() && e->pollFd() == -1, "child window is gone");
        check(e->open(s.parent()), "opens again");
        s.find();
        s.run(100);
        g.ed.reset(); // destroyed while open
        s.w.e = nullptr;
    }
    { // the host throws the editor away while it asks for a new size
        Rig g;
        Screen s(g);
        g.ed->setHost(&s.w);
        g.ed->open(s.parent());
        s.find();
        s.run(80);
        s.w.kill = &g.ed;
        g.ed->openPanel();
        s.run(60);
        const gui::Rect q = g.ed->panelItem(gui::Editor::kPanelSize300);
        s.down(cx(q), cy(q));
#ifdef _WIN32
        s.run(120);
#else
        for (int i = 0; i < 20 && g.ed; ++i) { usleep(30000); g.ed->onTick(); }
#endif
        check(!g.ed && s.childGone(), "editor deleted inside requestResize");
        gui::setPreferredScale(2.f);
    }
    { // host destroys the parent first
        Rig g;
        Screen s(g);
        g.ed->open(s.parent());
        s.find();
        s.run(80);
        const int k = g.sliderKnob();
        s.down(g.ed->knobs()[(size_t)k].cx, g.ed->knobs()[(size_t)k].cy);
        s.killParent();
        check(g.host->balanced(), "parent destroyed mid-drag: gesture ended");
        g.ed->close();
        g.ed->close();
        check(true, "close after the parent died");
    }
    { // two editors at once, closed in opposite order, many times
        for (int i = 0; i < 10; ++i) {
            Rig a, b;
            Screen sa(a), sb(b);
            a.ed->open(sa.parent());
            b.ed->open(sb.parent());
            sa.run(20);
            sb.run(20);
            if (i & 1) a.ed.reset(); else b.ed.reset();
            Screen& left = i & 1 ? sb : sa;
            left.run(40);
        }
        check(true, "open / close stress");
    }
}
} // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "logic", dir = argc > 2 ? argv[2] : "";
    useLocalSettings();
    std::printf("%s %s\n", pluginDescriptor().name, mode.c_str());
    if (mode == "bench") { bench(); return 0; }
    if (mode == "shots") { shots(dir.empty() ? "." : dir); return 0; }
    if (mode == "window") window(dir);
    else logic();
    std::printf("%s: %d checks, %d failed\n", pluginDescriptor().name, gChecks, gFails);
    return gFails;
}
