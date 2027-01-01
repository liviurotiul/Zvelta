// Linux side of the pixel GUI: a child window on its own Xlib connection (link X11 only). The host's run loop
// drives it: onTick() at ~30 Hz, and onFdReadable() when pollFd() has data if the host can watch a descriptor.
#if !defined(_WIN32)
#include "gui_platform.h"
#include "pixel_gui.h"
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace gui {

namespace {
// Xlib has one error handler per process and its default one exits. Ours is installed only while we read from
// our own connection, swallows errors of that connection (the host may destroy the parent at any time) and
// passes everything else on. Errors only surface while reading, so nothing arrives outside of a Trap.
struct Trap;
Trap* gTrap = nullptr;
int onError(Display* d, XErrorEvent* e);
struct Trap {
    Display* dpy;
    XErrorHandler old;
    Trap* outer;
    bool hit = false;
    explicit Trap(Display* d) : dpy(d), old(XSetErrorHandler(onError)), outer(gTrap) { gTrap = this; }
    ~Trap() { gTrap = outer; XSetErrorHandler(old); }
};
int onError(Display* d, XErrorEvent* e) {
    XErrorHandler next = nullptr;
    for (Trap* t = gTrap; t; t = t->outer) {
        if (t->dpy == d) { t->hit = true; return 0; }
        if (t->old != onError) next = t->old;
    }
    return next ? next(d, e) : 0;
}
} // namespace

struct NativeWindow {
    Display* dpy = nullptr;
    Window win = 0;
    GC gc = nullptr;
    Visual* visual = nullptr;
    Colormap cmap = 0;
    int depth = 24;
    bool direct = true;           // 32 bits per pixel, 0x00RRGGBB: our buffer can be sent as it is
    bool alphaBits = false;
    std::vector<uint32_t> conv;
    Cursor cursors[3] = {0, 0, 0};
    int cursor = -1;
    bool obscured = false, viewable = true;
    unsigned lastTick = 0, lastRender = 0, ticks = 0;
    Time clickTime = 0;           // double-click detection
    int clickX = 0, clickY = 0;
    bool clickArmed = false;
    enum { aAware, aEnter, aPosition, aStatus, aLeave, aDrop, aFinished, aSelection, aTypeList, aCopy, aUriList, aData, kAtoms };
    Atom atom[kAtoms] = {};       // file drops (XDND); all 0 in an editor that takes no files
    Window dropFrom = 0;
    bool dropFile = false;

    static NativeWindow* of(const Editor* e) { return (NativeWindow*)e->native_; }
    static unsigned mods(unsigned state) { return ((state & ShiftMask) ? kModShift : 0u) | ((state & ControlMask) ? kModCtrl : 0u); }

    void put(Editor* e, int y0, int y1) { // rows y0..y1 of the frame
        if (!win || !dpy) return;
        const int W = e->width();
        y0 = std::max(0, y0);
        y1 = std::min(e->height() - 1, y1);
        if (y1 < y0) return;
        const uint32_t* src = e->out_.data() + (size_t)y0 * W;
        const int rows = y1 - y0 + 1;
        if (!direct) { putSlow(src, W, y0, rows); return; }
        if (alphaBits) { // 32-bit windows: opaque
            conv.resize((size_t)W * rows);
            for (size_t i = 0; i < conv.size(); ++i) conv[i] = src[i] | 0xFF000000u;
            src = conv.data();
        }
        XImage im;
        std::memset(&im, 0, sizeof im);
        im.width = W;
        im.height = rows;
        im.format = ZPixmap;
        im.data = (char*)src;
        im.byte_order = hostOrder();
        im.bitmap_unit = 32;
        im.bitmap_bit_order = hostOrder();
        im.bitmap_pad = 32;
        im.depth = depth;
        im.bytes_per_line = W * 4;
        im.bits_per_pixel = 32;
        im.red_mask = 0xFF0000;
        im.green_mask = 0xFF00;
        im.blue_mask = 0xFF;
        if (XInitImage(&im)) XPutImage(dpy, win, gc, &im, 0, 0, 0, y0, (unsigned)W, (unsigned)rows);
    }
    void putSlow(const uint32_t* src, int W, int y0, int rows) { // unusual visuals (16 bit, swapped channels, ...)
        XImage* im = XCreateImage(dpy, visual, (unsigned)depth, ZPixmap, 0, nullptr, (unsigned)W, (unsigned)rows, 32, 0);
        if (!im) return;
        im->data = (char*)std::malloc((size_t)im->bytes_per_line * rows);
        if (im->data) {
            auto pack = [](uint32_t v8, unsigned long mask) {
                if (!mask) return 0ul;
                const int sh = __builtin_ctzl(mask), bits = __builtin_popcountl(mask);
                const unsigned long v = bits >= 8 ? (unsigned long)v8 << (bits - 8) : v8 >> (8 - bits);
                return (v << sh) & mask;
            };
            for (int y = 0; y < rows; ++y)
                for (int x = 0; x < W; ++x) {
                    const uint32_t c = src[(size_t)y * W + x];
                    XPutPixel(im, x, y, pack((c >> 16) & 255, visual->red_mask) | pack((c >> 8) & 255, visual->green_mask) | pack(c & 255, visual->blue_mask));
                }
            XPutImage(dpy, win, gc, im, 0, 0, 0, y0, (unsigned)W, (unsigned)rows);
        }
        XDestroyImage(im); // frees data
    }
    static int hostOrder() { const int one = 1; return *(const char*)&one ? LSBFirst : MSBFirst; }

    void render(Editor* e) {
        lastRender = platform::millis();
        e->renderFrame();
        int y0, y1;
        if (e->takeDirty(y0, y1)) put(e, y0, y1);
    }
    void setCursor(CursorKind k) {
        if (cursor == (int)k || !win) return;
        cursor = (int)k;
        static const unsigned shape[3] = {XC_left_ptr, XC_hand2, XC_sb_v_double_arrow};
        if (!cursors[cursor]) cursors[cursor] = XCreateFontCursor(dpy, shape[cursor]);
        XDefineCursor(dpy, win, cursors[cursor]);
    }

    // XDND: the other side says enter, position, ..., drop; we answer status and finished, and fetch the file list from it
    void acceptDrops() {
        static const char* const names[kAtoms] = {"XdndAware", "XdndEnter", "XdndPosition", "XdndStatus", "XdndLeave", "XdndDrop", "XdndFinished",
                                                  "XdndSelection", "XdndTypeList", "XdndActionCopy", "text/uri-list", "ZVELTA_DROP"};
        XInternAtoms(dpy, (char**)names, kAtoms, False, atom);
        const long version = 5;
        XChangeProperty(dpy, win, atom[aAware], XA_ATOM, 32, PropModeReplace, (const unsigned char*)&version, 1);
    }
    void answer(int type, bool yes) {
        XEvent m;
        std::memset(&m, 0, sizeof m);
        m.xclient.type = ClientMessage;
        m.xclient.window = dropFrom;
        m.xclient.message_type = atom[type];
        m.xclient.format = 32;
        m.xclient.data.l[0] = (long)win;
        m.xclient.data.l[1] = yes;
        m.xclient.data.l[type == aStatus ? 4 : 2] = yes ? (long)atom[aCopy] : 0;
        XSendEvent(dpy, dropFrom, False, NoEventMask, &m);
    }
    std::string property(Window w, Atom name, Atom want, bool remove) { // 64 KB at most
        Atom type = 0;
        int format = 0;
        unsigned long count = 0, rest = 0;
        unsigned char* d = nullptr;
        std::string s;
        if (XGetWindowProperty(dpy, w, name, 0, 16384, remove ? True : False, want, &type, &format, &count, &rest, &d) == Success && d && type == want)
            s.assign((const char*)d, count * (format == 32 ? sizeof(long) : (size_t)format / 8));
        if (d) XFree(d);
        return s;
    }
    void dropMessage(const XClientMessageEvent& m) {
        const long* l = m.data.l;
        if (m.message_type == atom[aEnter]) {
            dropFrom = (Window)l[0];
            dropFile = false;
            for (int i = 2; i < 5; ++i) dropFile = dropFile || (Atom)l[i] == atom[aUriList];
            if (l[1] & 1) { // more than three types
                const std::string s = property(dropFrom, atom[aTypeList], XA_ATOM, false);
                for (size_t i = 0; i + sizeof(Atom) <= s.size(); i += sizeof(Atom)) { Atom a; std::memcpy(&a, s.data() + i, sizeof a); dropFile = dropFile || a == atom[aUriList]; }
            }
        } else if (!dropFrom || (Window)l[0] != dropFrom) return;
        else if (m.message_type == atom[aPosition]) answer(aStatus, dropFile);
        else if (m.message_type == atom[aLeave]) dropFrom = 0;
        else if (m.message_type == atom[aDrop]) {
            if (dropFile) XConvertSelection(dpy, atom[aSelection], atom[aUriList], atom[aData], win, (Time)l[2]);
            else { answer(aFinished, false); dropFrom = 0; }
        }
    }
    static void dropped(Editor* e, NativeWindow* n, bool got) { // may close the editor
        const std::shared_ptr<bool> alive = e->alive_;
        const std::string s = got ? n->property(n->win, n->atom[aData], n->atom[aUriList], true) : std::string();
        bool used = false;
        for (size_t a = 0; a < s.size() && !used;) {
            const size_t b = std::min(s.find_first_of("\r\n", a), s.size());
            std::string u = s.substr(a, b - a), path;
            a = b + 1;
            if (u.compare(0, 7, "file://")) continue;
            u.erase(0, std::min(u.find('/', 7), u.size())); // file:///x or file://host/x
            for (size_t i = 0; i < u.size(); ++i) {
                unsigned v = 0;
                if (u[i] == '%' && i + 2 < u.size() && std::sscanf(u.c_str() + i + 1, "%2x", &v) == 1 && v) { path += (char)v; i += 2; }
                else path += u[i];
            }
            used = !path.empty() && e->fileDropped(path.c_str());
            if (!*alive || e->native_ != n) return;
        }
        n->answer(aFinished, used);
        n->dropFrom = 0;
        n->render(e);
    }

    // handles what has arrived; false = the editor (and this object) is gone
    static bool drain(Editor* e) {
        const std::shared_ptr<bool> alive = e->alive_;
        NativeWindow* n = of(e);
        bool dirty = false;
        while (XPending(n->dpy) > 0) {
            XEvent ev;
            XNextEvent(n->dpy, &ev);
            if (ev.xany.window != n->win) continue;
            switch (ev.type) {
            case Expose:
                n->put(e, ev.xexpose.y, ev.xexpose.y + ev.xexpose.height - 1);
                break;
            case MotionNotify: {
                while (XCheckTypedWindowEvent(n->dpy, n->win, MotionNotify, &ev)) {} // only the newest position counts
                if (std::abs(ev.xmotion.x - n->clickX) > 4 || std::abs(ev.xmotion.y - n->clickY) > 4) n->clickArmed = false; // a drag is no click
                if (e->dragging() && !(ev.xmotion.state & Button1Mask)) e->evUp();
                if (*alive && e->native_ == n) e->evMove(ev.xmotion.x, ev.xmotion.y, mods(ev.xmotion.state));
                if (*alive && e->native_ == n) {
                    n->setCursor(e->cursorAt(ev.xmotion.x, ev.xmotion.y));
                    dirty = dirty || e->dragging();
                }
                break;
            }
            case ButtonPress: {
                const XButtonEvent& b = ev.xbutton;
                if (b.button == Button1) {
                    const bool dbl = n->clickArmed && b.time - n->clickTime < 400 && std::abs(b.x - n->clickX) <= 4 && std::abs(b.y - n->clickY) <= 4;
                    n->clickArmed = !dbl;
                    n->clickTime = b.time;
                    n->clickX = b.x;
                    n->clickY = b.y;
                    e->evDown(b.x, b.y, mods(b.state), dbl);
                    dirty = true;
                } else if (b.button == Button3) {
                    n->clickArmed = false;
                    e->evRight(b.x, b.y);
                    dirty = true;
                } else if (b.button == Button4 || b.button == Button5) {
                    e->evWheel(b.x, b.y, b.button == Button4 ? 1.f : -1.f, mods(b.state));
                    dirty = true;
                }
                break;
            }
            case ButtonRelease:
                if (ev.xbutton.button == Button1) e->evUp(); // the server grabbed the pointer for us since the press
                break;
            case EnterNotify:
                e->evMove(ev.xcrossing.x, ev.xcrossing.y, mods(ev.xcrossing.state));
                if (*alive && e->native_ == n) n->setCursor(e->cursorAt(ev.xcrossing.x, ev.xcrossing.y));
                break;
            case LeaveNotify:
                if (ev.xcrossing.mode == NotifyNormal || ev.xcrossing.mode == NotifyUngrab) e->evLeave();
                break;
            case VisibilityNotify:
                n->obscured = ev.xvisibility.state == VisibilityFullyObscured;
                break;
            case MapNotify: n->viewable = true; break;
            case UnmapNotify: n->viewable = false; break;
            case ClientMessage:
                if (n->atom[aAware] && ev.xclient.format == 32) n->dropMessage(ev.xclient);
                break;
            case SelectionNotify:
                if (n->dropFrom && ev.xselection.selection == n->atom[aSelection]) dropped(e, n, ev.xselection.property != 0);
                break;
            case DestroyNotify: // the host destroyed the parent without closing us first
                n->win = 0;
                e->evUp();
                break;
            default: break;
            }
            if (!*alive || e->native_ != n) return false;
        }
        if (dirty && platform::millis() - n->lastRender >= 14) n->render(e);
        return true;
    }
};

bool Editor::open(void* parent) {
    if (!parent) return false;
    close();
    Display* d = XOpenDisplay(nullptr);
    if (!d) return false;
    Trap trap(d);
    const Window up = (Window)(uintptr_t)parent;
    XWindowAttributes pa;
    if (!XGetWindowAttributes(d, up, &pa) || trap.hit) {
        XCloseDisplay(d);
        return false;
    }
    NativeWindow* n = new NativeWindow;
    n->dpy = d;
    // our own 24-bit TrueColor visual works inside a parent of any depth; otherwise take the parent's
    XVisualInfo vi;
    const int screen = XScreenNumberOfScreen(pa.screen);
    if (XMatchVisualInfo(d, screen, 24, TrueColor, &vi)) { n->visual = vi.visual; n->depth = 24; }
    else { n->visual = pa.visual; n->depth = pa.depth; }
    n->cmap = XCreateColormap(d, up, n->visual, AllocNone);
    int bpp = 0, count = 0;
    if (XPixmapFormatValues* f = XListPixmapFormats(d, &count)) {
        for (int i = 0; i < count; ++i) if (f[i].depth == n->depth) bpp = f[i].bits_per_pixel;
        XFree(f);
    }
    n->direct = bpp == 32 && n->visual->red_mask == 0xFF0000 && n->visual->green_mask == 0xFF00 && n->visual->blue_mask == 0xFF;
    n->alphaBits = n->depth == 32;

    XSetWindowAttributes a;
    std::memset(&a, 0, sizeof a);
    a.background_pixmap = 0; // None: no flash of background before our picture
    a.border_pixel = 0;
    a.bit_gravity = NorthWestGravity;
    a.colormap = n->cmap;
    a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | EnterWindowMask | LeaveWindowMask |
                   StructureNotifyMask | VisibilityChangeMask;
    n->win = XCreateWindow(d, up, 0, 0, (unsigned)width(), (unsigned)height(), 0, n->depth, InputOutput, n->visual,
                           CWBackPixmap | CWBorderPixel | CWBitGravity | CWColormap | CWEventMask, &a);
    n->gc = XCreateGC(d, n->win, 0, nullptr);
    const Atom info = XInternAtom(d, "_XEMBED_INFO", False);
    const long embed[2] = {0, 1}; // protocol version 0, XEMBED_MAPPED
    XChangeProperty(d, n->win, info, info, 32, PropModeReplace, (const unsigned char*)embed, 2);
    if (acceptFiles_) n->acceptDrops();
    XSync(d, False);
    if (trap.hit || !n->win) {
        XCloseDisplay(d);
        delete n;
        return false;
    }
    native_ = n;
    opened();
    XMapWindow(d, n->win);
    XFlush(d);
    n->lastTick = n->lastRender = platform::millis();
    return true;
}

void Editor::close() {
    if (!native_) return;
    NativeWindow* n = NativeWindow::of(this);
    native_ = nullptr;
    closing();
    Trap trap(n->dpy);
    for (Cursor c : n->cursors) if (c) XFreeCursor(n->dpy, c);
    if (n->gc) XFreeGC(n->dpy, n->gc);
    if (n->win) XDestroyWindow(n->dpy, n->win);
    if (n->cmap) XFreeColormap(n->dpy, n->cmap);
    XCloseDisplay(n->dpy); // waits for the server, late errors end in the trap
    delete n;
}

void Editor::nativeResize() {
    NativeWindow* n = NativeWindow::of(this);
    if (!n->win) return;
    Trap trap(n->dpy);
    XResizeWindow(n->dpy, n->win, (unsigned)width(), (unsigned)height());
    XFlush(n->dpy);
}

int Editor::pollFd() const { return native_ ? ConnectionNumber(NativeWindow::of(this)->dpy) : -1; }

void Editor::onFdReadable() {
    if (!native_) return;
    Trap trap(NativeWindow::of(this)->dpy);
    if (NativeWindow::drain(this)) XFlush(NativeWindow::of(this)->dpy);
}

void Editor::onTick() {
    if (!native_) return;
    NativeWindow* n = NativeWindow::of(this);
    Trap trap(n->dpy);
    if (!NativeWindow::drain(this)) return;
    const unsigned now = platform::millis();
    if (now - n->lastTick >= 24) { // a host with a faster timer must not speed up the animation
        n->lastTick = now;
        const std::shared_ptr<bool> alive = alive_;
        evTick();
        if (!*alive || native_ != n) return;
        if (++n->ticks % 15 == 0 && n->win) { // unmapped somewhere above us?
            XWindowAttributes wa;
            n->viewable = XGetWindowAttributes(n->dpy, n->win, &wa) && wa.map_state == IsViewable;
        }
        if (n->win && n->viewable && !n->obscured) n->render(this);
    }
    XFlush(n->dpy);
}

// ---------------------------------------------------------------- settings file
namespace platform {
namespace {
std::string settingsDir() {
    const char* x = std::getenv("XDG_CONFIG_HOME");
    if (x && x[0] == '/') return std::string(x) + "/zvelta";
    const char* h = std::getenv("HOME");
    return h && h[0] ? std::string(h) + "/.config/zvelta" : std::string();
}
} // namespace

bool readSettings(std::string& text) {
    const std::string dir = settingsDir();
    if (dir.empty()) return false;
    FILE* f = std::fopen((dir + "/settings.ini").c_str(), "rb");
    if (!f) return false;
    char buf[4096];
    const size_t n = std::fread(buf, 1, sizeof buf, f);
    std::fclose(f);
    text.assign(buf, n);
    return true;
}

bool writeSettings(const std::string& text) {
    const std::string dir = settingsDir();
    if (dir.empty()) return false;
    for (size_t p = 1; p <= dir.size(); ++p) // mkdir -p
        if (p == dir.size() || dir[p] == '/') mkdir(dir.substr(0, p).c_str(), 0755);
    char pid[32];
    std::snprintf(pid, sizeof pid, "/settings.%d", (int)getpid());
    const std::string tmp = dir + pid, file = dir + "/settings.ini";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    if (std::fclose(f) == 0 && ok && std::rename(tmp.c_str(), file.c_str()) == 0) return true;
    std::remove(tmp.c_str());
    return false;
}

unsigned millis() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned)((unsigned long long)t.tv_sec * 1000ull + (unsigned long long)t.tv_nsec / 1000000ull);
}
} // namespace platform

} // namespace gui
#endif
