// Linux: a WAV dropped on the real window. This file plays the program the file is dragged from (XDND).
#include "crater_test_kit.h"

#include "crater_editor.h"

#if defined(_WIN32)
namespace crater_test { bool canDrop() { return false; } void dropSection() {} }
#else
#include <X11/Xatom.h>
#include <X11/Xlib.h>

namespace crater_test {
namespace {
struct Source {
    Display* d = XOpenDisplay(nullptr);
    Window parent = 0, me = 0, target = 0;
    std::string files;
    bool asked = false;
    Atom a(const char* n) const { return XInternAtom(d, n, 0); }
    void open() {
        parent = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 800, 540, 0, 0, 0);
        me = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 10, 10, 0, 0, 0);
        XMapWindow(d, parent);
        XSync(d, 0);
    }
    bool aware() { // finds the editor's window and its announcement
        Window r, p, *kids = nullptr;
        unsigned n = 0;
        XQueryTree(d, parent, &r, &p, &kids, &n);
        target = n ? kids[0] : 0;
        if (kids) XFree(kids);
        Atom t = 0; int f = 0; unsigned long count = 0, rest = 0; unsigned char* v = nullptr;
        if (target) XGetWindowProperty(d, target, a("XdndAware"), 0, 1, 0, XA_ATOM, &t, &f, &count, &rest, &v);
        const bool yes = v && count == 1 && *(const long*)v == 5;
        if (v) XFree(v);
        return yes;
    }
    void send(const char* what, long l1, long l2, long l3, long l4) {
        XEvent e = {};
        e.xclient.type = ClientMessage; e.xclient.window = target; e.xclient.message_type = a(what); e.xclient.format = 32;
        e.xclient.data.l[0] = (long)me; e.xclient.data.l[1] = l1; e.xclient.data.l[2] = l2; e.xclient.data.l[3] = l3; e.xclient.data.l[4] = l4;
        XSendEvent(d, target, 0, NoEventMask, &e);
        XSync(d, 0);
    }
    // lets the editor run and answers it; the "yes" bit of the message waited for, -1 if it doesn't come
    int answer(gui::Editor& ed, const char* what) {
        for (const double t0 = nowMs(); nowMs() - t0 < 2000; sleepMs(2)) {
            ed.onTick();
            XSync(d, 0);
            while (XPending(d)) {
                XEvent e;
                XNextEvent(d, &e);
                if (e.type == SelectionRequest) {
                    const auto& q = e.xselectionrequest;
                    asked = true;
                    XChangeProperty(d, q.requestor, q.property, q.target, 8, PropModeReplace, (const unsigned char*)files.data(), (int)files.size());
                    XEvent n = {};
                    n.xselection.type = SelectionNotify; n.xselection.requestor = q.requestor; n.xselection.selection = q.selection;
                    n.xselection.target = q.target; n.xselection.property = q.property; n.xselection.time = q.time;
                    XSendEvent(d, q.requestor, 0, NoEventMask, &n);
                } else if (e.type == ClientMessage && e.xclient.message_type == a(what)) return (int)(e.xclient.data.l[1] & 1);
            }
        }
        return -1;
    }
};
std::string uri(const std::string& path) {
    std::string s = "file://";
    for (const char c : path) { char b[4]; if (std::isalnum((unsigned char)c) || c == '/' || c == '.') s += c; else { std::snprintf(b, sizeof b, "%%%02X", (unsigned)(unsigned char)c); s += b; } }
    return s;
}
} // namespace

bool canDrop() {
    Display* d = XOpenDisplay(nullptr);
    if (d) XCloseDisplay(d);
    return d != nullptr;
}
void dropSection() {
    Source s;
    const std::string snare = writeTestSnare("drop \xC3\xA4 100%.wav", 44100, 16);
    Host h(48000, false);
    std::unique_ptr<gui::Editor> ed(h.core->createEditor());
    s.open();
    TK_CHECK(ed->open((void*)(uintptr_t)s.parent), "the editor doesn't open");
    ed->onTick();
    TK_CHECK(s.aware(), "the window doesn't say that it takes drops");
    XSetSelectionOwner(s.d, s.a("XdndSelection"), s.me, CurrentTime);
    const long v5 = 5L << 24, uris = (long)s.a("text/uri-list"), text = (long)s.a("text/plain"), copy = (long)s.a("XdndActionCopy");

    s.send("XdndEnter", v5, text, 0, 0);                                       // text: refused
    s.send("XdndPosition", 0, 100 << 16 | 100, CurrentTime, copy);
    TK_CHECK(s.answer(*ed, "XdndStatus") == 0, "takes text");
    s.send("XdndLeave", 0, 0, 0, 0);

    s.send("XdndEnter", v5, text, uris, 0);                                    // a picture: fetched, refused
    s.send("XdndPosition", 0, 100 << 16 | 100, CurrentTime, copy);
    TK_CHECK(s.answer(*ed, "XdndStatus") == 1, "refuses files");
    s.files = "file:///tmp/picture.png\r\n";
    s.send("XdndDrop", 0, CurrentTime, 0, 0);
    TK_CHECK(s.answer(*ed, "XdndFinished") == 0 && s.asked && h.core->param(P_SNARE) < 0.5f, "a picture was taken");

    Atom many[5] = {(Atom)text, s.a("UTF8_STRING"), s.a("TEXT"), s.a("text/html"), (Atom)uris};      // the WAV, offered in five types
    XChangeProperty(s.d, s.me, s.a("XdndTypeList"), XA_ATOM, 32, PropModeReplace, (const unsigned char*)many, 5);
    s.files = "# a comment\r\n" + uri(snare) + "\r\n";
    s.send("XdndEnter", v5 | 1, text, 0, 0);
    s.send("XdndPosition", 0, 100 << 16 | 100, CurrentTime, copy);
    TK_CHECK(s.answer(*ed, "XdndStatus") == 1, "refuses files offered in many types");
    s.send("XdndDrop", 0, CurrentTime, 0, 0);
    TK_CHECK(s.answer(*ed, "XdndFinished") == 1, "the WAV was refused");
    TK_CHECK(h.engine().snarePath() == snare && h.core->param(P_SNARE) > 0.5f, "the snare is \"%s\"", h.engine().snarePath().c_str());
    ed->close();
    XCloseDisplay(s.d);
    removeTestSnares();
}
} // namespace crater_test
#endif
