// Windows side of the pixel GUI: a WS_CHILD window with its own ~30 Hz timer. No modal loops anywhere, so the
// host may close the editor at any moment; every message handler checks `alive` after calling into the editor.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <cstdio>
#include "gui_platform.h"
#include "pixel_gui.h"

namespace gui {

namespace {
HINSTANCE moduleInstance() { // the plugin DLL this code is linked into, not the host's exe
    HMODULE m = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&moduleInstance, &m);
    return (HINSTANCE)m;
}
int gClassRef = 0;
char gClassName[64];

void releaseClass() {
    if (--gClassRef == 0) UnregisterClassA(gClassName, moduleInstance());
}
} // namespace

struct NativeWindow {
    // render and invalidate only the rows that changed
    static void render(Editor* e, HWND h) {
        e->renderFrame();
        lastRender(h, true);
        int y0, y1;
        if (!e->takeDirty(y0, y1)) return;
        const RECT r = {0, y0, e->width(), y1 + 1};
        InvalidateRect(h, &r, FALSE);
    }
    // time since the last frame, kept in the window itself
    static DWORD lastRender(HWND h, bool set) {
        const DWORD now = GetTickCount();
        if (set) SetWindowLongPtrA(h, 0, (LONG_PTR)now);
        return now - (DWORD)GetWindowLongPtrA(h, 0);
    }
    static bool visible(HWND h) { return IsWindowVisible(h) && !IsIconic(GetAncestor(h, GA_ROOT)); }

    static void paint(Editor* e, HWND h) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        const int W = e->width(), H = e->height();
        const int y0 = std::max(0, (int)ps.rcPaint.top), y1 = std::min(H, (int)ps.rcPaint.bottom);
        if (y1 > y0 && e->out_.size() == (size_t)W * H) {
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = W;
            bi.bmiHeader.biHeight = -(y1 - y0);
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            SetDIBitsToDevice(dc, 0, y0, (DWORD)W, (DWORD)(y1 - y0), 0, 0, 0, (UINT)(y1 - y0), e->out_.data() + (size_t)y0 * W, &bi, DIB_RGB_COLORS);
        }
        EndPaint(h, &ps);
    }

    static unsigned mods(WPARAM w) { return ((w & MK_SHIFT) ? kModShift : 0u) | ((w & MK_CONTROL) ? kModCtrl : 0u); }

    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        Editor* e = (Editor*)GetWindowLongPtrA(h, GWLP_USERDATA);
        if (!e) return DefWindowProcA(h, m, w, l);
        const std::shared_ptr<bool> alive = e->alive_; // a callback into the host may delete e
        auto usable = [&] { return *alive && e->native_ == h; };
        const int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        switch (m) {
        case WM_TIMER:
            e->evTick();
            if (usable() && visible(h)) render(e, h);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            paint(e, h);
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            e->evDown(x, y, mods(w), m == WM_LBUTTONDBLCLK);
            if (!usable()) return 0;
            if (e->dragging()) SetCapture(h);
            if (usable()) render(e, h);
            return 0;
        case WM_LBUTTONUP:
            e->evUp();
            if (usable() && GetCapture() == h) ReleaseCapture();
            return 0;
        case WM_CAPTURECHANGED:
        case WM_CANCELMODE:
            e->evUp();
            return 0;
        case WM_RBUTTONDOWN:
            e->evRight(x, y);
            if (usable()) render(e, h);
            return 0;
        case WM_MOUSEMOVE: {
            if (e->dragging() && !(w & MK_LBUTTON)) { // the button came up where we could not see it
                e->evUp();
                if (usable() && GetCapture() == h) ReleaseCapture();
                if (!usable()) return 0;
            }
            TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h, 0};
            TrackMouseEvent(&t);
            e->evMove(x, y, mods(w));
            // follow a drag faster than the timer does
            if (usable() && e->dragging() && lastRender(h, false) >= 14) render(e, h);
            return 0;
        }
        case WM_MOUSELEAVE:
            e->evLeave();
            return 0;
        case WM_MOUSEWHEEL: {
            POINT pt = {x, y};
            ScreenToClient(h, &pt);
            if (!e->evWheel(pt.x, pt.y, (float)GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA, mods(GET_KEYSTATE_WPARAM(w)))) break; // to the parent
            if (usable() && lastRender(h, false) >= 14) render(e, h);
            return 0;
        }
        case WM_DROPFILES: {
            const HDROP d = (HDROP)w;
            const UINT n = DragQueryFileW(d, 0xFFFFFFFFu, nullptr, 0);
            for (UINT i = 0; i < n && usable(); ++i) {
                std::vector<wchar_t> wp((size_t)DragQueryFileW(d, i, nullptr, 0) + 1);
                DragQueryFileW(d, i, wp.data(), (UINT)wp.size());
                const int len = WideCharToMultiByte(CP_UTF8, 0, wp.data(), -1, nullptr, 0, nullptr, nullptr);
                if (len <= 1) continue;
                std::vector<char> u8((size_t)len);
                WideCharToMultiByte(CP_UTF8, 0, wp.data(), -1, u8.data(), len, nullptr, nullptr);
                if (e->fileDropped(u8.data())) break; // one file is enough
            }
            DragFinish(d);
            if (usable()) render(e, h);
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(l) == HTCLIENT) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(h, &pt);
                const CursorKind k = e->cursorAt(pt.x, pt.y);
                SetCursor(LoadCursorA(nullptr, k == CursorKind::Hand ? IDC_HAND : k == CursorKind::Drag ? IDC_SIZENS : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_NCDESTROY: // the host destroyed the parent without closing us first
            SetWindowLongPtrA(h, GWLP_USERDATA, 0);
            if (e->native_ == h) {
                e->native_ = nullptr;
                e->closing();
                releaseClass();
            }
            break;
        }
        return DefWindowProcA(h, m, w, l);
    }
};

bool Editor::open(void* parent) {
    if (!parent) return false;
    close();
    HINSTANCE hi = moduleInstance();
    if (gClassRef++ == 0) {
        std::snprintf(gClassName, sizeof gClassName, "PixelEditor_%p", (void*)hi);
        WNDCLASSEXA wc = {};
        wc.cbSize = sizeof wc;
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = NativeWindow::proc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
        wc.cbWndExtra = sizeof(LONG_PTR);
        wc.lpszClassName = gClassName;
        UnregisterClassA(gClassName, hi); // left over if a host tore a window down behind our back
        RegisterClassExA(&wc);
    }
    HWND h = CreateWindowExA(0, gClassName, "", WS_CHILD, 0, 0, width(), height(), (HWND)parent, nullptr, hi, nullptr);
    if (!h) {
        releaseClass();
        return false;
    }
    native_ = h;
    opened(); // first frame is ready before the window shows
    SetWindowLongPtrA(h, GWLP_USERDATA, (LONG_PTR)this);
    if (acceptFiles_) DragAcceptFiles(h, TRUE);
    ShowWindow(h, SW_SHOWNA);
    SetTimer(h, 1, 33, nullptr);
    return true;
}

void Editor::close() {
    if (!native_) return;
    HWND h = (HWND)native_;
    native_ = nullptr;
    closing();
    if (IsWindow(h)) {
        KillTimer(h, 1);
        SetWindowLongPtrA(h, GWLP_USERDATA, 0);
        DestroyWindow(h);
    }
    releaseClass();
}

void Editor::nativeResize() {
    SetWindowPos((HWND)native_, nullptr, 0, 0, width(), height(), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect((HWND)native_, nullptr, FALSE);
}

int Editor::pollFd() const { return -1; }
void Editor::onFdReadable() {}
void Editor::onTick() {}

// ---------------------------------------------------------------- settings file
namespace platform {
namespace {
std::wstring settingsDir() {
    wchar_t buf[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    return n > 0 && n < MAX_PATH ? std::wstring(buf) + L"\\Zvelta" : std::wstring();
}
} // namespace

bool readSettings(std::string& text) {
    const std::wstring dir = settingsDir();
    if (dir.empty()) return false;
    FILE* f = _wfopen((dir + L"\\settings.ini").c_str(), L"rb");
    if (!f) return false;
    char buf[4096];
    const size_t n = std::fread(buf, 1, sizeof buf, f);
    std::fclose(f);
    text.clear();
    for (size_t i = 0; i < n; ++i) if (buf[i] != '\r') text += buf[i];
    return true;
}

bool writeSettings(const std::string& text) {
    const std::wstring dir = settingsDir();
    if (dir.empty()) return false;
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring file = dir + L"\\settings.ini", tmp = dir + L"\\settings.tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return false;
    const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    std::fclose(f);
    if (ok && MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(tmp.c_str());
    return false;
}

unsigned millis() { return (unsigned)GetTickCount(); }
} // namespace platform

} // namespace gui
#endif // _WIN32
