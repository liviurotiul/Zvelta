#pragma once
// Retro pixel-art GUI toolkit shared by all plugins.
// Draw into a low-res Canvas; the Editor upscales it (1x .. 4x, default 2x), adds the CRT look (scanlines,
// phosphor glow, curved glass) over the screen rect and shows it in a child window at ~30 fps.
// Platform code: gui_win32.cpp (Windows) and gui_x11.cpp (Linux). Everything here is platform-neutral.
//
// Built in for every plugin: preset browser, wheel on the preset selector (one notch = one preset), the cursive "zvelta"
// mark (bottom left) with its panel (window size, animation, A/B, undo/redo, randomize, reset), tooltips, right-click
// reset, power-on animation.
//
// Layout: every plugin uses the same skeleton -
// CRT (header + preset selector + display + readout), sectioned knob panel on a 6-column grid
// (heroes left, OUTPUT column C6 right) and a bottom strip. Only materials and colours differ.
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>
#include "../core/plugin_core.h"
#include "gui_fx.h"

namespace gui {

struct Rect { int x0, y0, x1, y1; constexpr bool contains(int x, int y) const { return x >= x0 && x <= x1 && y >= y0 && y <= y1; } };

// ---------------------------------------------------------------- CRT colours
struct CrtStyle {
    uint32_t screen = 0;              // screen background
    uint32_t bright = 0, mid = 0, dim = 0, faint = 0; // phosphor levels
    uint32_t bezel = 0x45413A, bezelHi = 0x5E594E, bezelLo = 0x2C2A25;
    uint32_t corner = 0xFFFFFFFF;     // case colour put into the bezel's 4 corner pixels (0xFFFFFFFF = leave)
    bool bezelDrawn = true;           // false: the material draws its own bezel around kScreen
    static constexpr uint32_t kAuto = 0xFFFFFFFF;
    uint32_t bar = kAuto;             // behind the selected category of the browser, under `bright` text (kAuto = dim)
};

// Extra glyphs of the 5x7 font; put the char into a buffer, e.g. snprintf(b, n, "F%c1", kGlyphSharp).
// ('#' is a solid block for historical reasons.)
constexpr char kGlyphSharp = '\x01', kGlyphFlat = '\x02', kGlyphUp = '\x03', kGlyphDown = '\x04', kGlyphUndo = '\x05',
               kGlyphRedo = '\x06', kGlyphNote = '\x07', kGlyphDot = '\x08', kGlyphDegree = '\x0E', kGlyphCross = '\x0F';

struct Canvas {
    int w = 0, h = 0;
    std::vector<uint32_t> px; // 0x00RRGGBB

    void resize(int W, int H) { w = W; h = H; px.assign((size_t)W * H, 0); }
    inline void put(int x, int y, uint32_t c) { if ((unsigned)x < (unsigned)w && (unsigned)y < (unsigned)h) px[(size_t)y * w + x] = c; }
    void fill(int x, int y, int fw, int fh, uint32_t c);
    void hline(int x0, int x1, int y, uint32_t c, int step = 1);
    void vline(int x, int y0, int y1, uint32_t c, int step = 1);
    void bevel(int x, int y, int bw, int bh, uint32_t hi, uint32_t lo);
    void disc(int cx, int cy, int r, uint32_t c);
    void line(int x0, int y0, int x1, int y1, uint32_t c);
    // 5x7 pixel font, upper-case; advance = 6*scale
    static int textW(const char* s, int scale = 1);
    void text(int x, int y, const char* s, uint32_t c, int scale = 1);
    void textC(int cx, int y, const char* s, uint32_t c, int scale = 1);
    void textR(int rx, int y, const char* s, uint32_t c, int scale = 1);
    // engraved label: highlight offset by (1,1) under the ink
    void textEngraved(int cx, int y, const char* s, uint32_t ink, uint32_t hi);
    inline uint32_t get(int x, int y) const { return (unsigned)x < (unsigned)w && (unsigned)y < (unsigned)h ? px[(size_t)y * w + x] : 0; }
    // mix c over the pixel, a = 0..1; add = light on top (glow)
    inline void blend(int x, int y, uint32_t c, float a) { if ((unsigned)x < (unsigned)w && (unsigned)y < (unsigned)h) { uint32_t& p = px[(size_t)y * w + x]; p = mixColour(p, c, a); } }
    inline void add(int x, int y, uint32_t c) { if ((unsigned)x < (unsigned)w && (unsigned)y < (unsigned)h) { uint32_t& p = px[(size_t)y * w + x]; p = addColour(p, c); } }
    // antialiased line of the given width (canvas px, float coordinates of pixel centres)
    void lineAA(float x0, float y0, float x1, float y1, float width, uint32_t c);

    // Noted by the toolkit's draw functions for the Editor (you never set these yourself).
    struct Notes {
        bool brand = false;                              // drawBottomStrip(): show the zvelta mark
        uint32_t brandCol = 0, brandHi = 0, brandShadow = 0;
        char name[32] = "", version[16] = "";
        bool crt = false;                                // drawPresetSelector(): CRT colours for the overlays
        CrtStyle crtStyle;
    } notes;
};

struct KnobStyle {
    uint32_t ink = 0x3B3424, inkHi = 0xEBE3CC;          // label + engraving highlight
    uint32_t ringOn = 0xFF9A1F, ringGlow = 0x8A5A20, ringOff = 0x9A8F72;
    uint32_t shadow = 0xB0A586;
    uint32_t lcdBg = 0x06120A, lcdText = 0x2FAE5C, lcdActive = 0x4DFF88;
    uint32_t lcdLo = 0xA89C7C, lcdHi = 0xEBE3CC;
    uint32_t pointer = 0xF0E8D0;
    uint32_t activeLabelBg = 0x3B3424, activeLabel = 0xFF9A1F;
};

// ---------------------------------------------------------------- knob sizes
// Button = latching or momentary push-button for on/off params (stepCount == 1): label above, square cap
// with an LED, ON/OFF (or the param's own text) in the LCD below. Same footprint as a Small knob.
enum class KnobSize : uint8_t { Hero, Standard, Small, Button };

struct KnobGeom {
    int body, cap, ring, dots;   // skirt radius, cap radius, LED ring radius, ring dot count
    float ptr0, ptr1;            // pointer from..to radius
    int labelDy, lcdDy, lcdW;    // label text at cy+labelDy; LCD bevel at (cx - lcdW/2, cy + lcdDy), 13 tall
    int hitDx, hitUp, hitDown;   // hit box: cx +- hitDx, cy - hitUp .. cy + hitDown
    int maxValue, maxLabel;      // max characters that fit in the LCD / label
    int well;                    // radius for a recessed plate behind the knob (materials that draw one)
    bool ridges, glow;           // ridged skirt / ring glow pixels
};
const KnobGeom& knobGeom(KnobSize s);

// Size-aware knob: LED dot ring, ridged skirt, pointer, value LCD below, engraved label above.
// A value that does not fit the LCD loses its spaces first, then gets cut.
void drawKnob(Canvas& c, int cx, int cy, KnobSize size, float v, const char* label, const char* value, bool active,
              const KnobStyle& s);
// Old signature = KnobSize::Standard (kept so unmigrated plugins still compile).
void drawKnob(Canvas& c, int cx, int cy, float v, const char* label, const char* value, bool active,
              const KnobStyle& s);
// Smooth (antialiased) pointer line from radius r0 to r1 for value v; use it in drawKnobCap() for custom caps.
void drawKnobPointer(Canvas& c, int cx, int cy, float r0, float r1, float v, float width, uint32_t col);

// ---------------------------------------------------------------- shared grid
namespace layout {
    constexpr int colX(int col) { return 50 + 60 * (col - 1); }       // column centre, col 1..6
    constexpr int colLeft(int col) { return 20 + 60 * (col - 1); }    // first pixel of a column
    constexpr int colRight(int col) { return 19 + 60 * col; }         // last pixel of a column
    constexpr int kRowTop = 148, kRowBottom = 215, kHeroY = 182;      // standard rows / hero
    constexpr int kSmallTop = 142, kSmallBottom = 209;                // small knobs (C6)
    constexpr int kOutputCol = 6;
    constexpr int kTitleY = 105, kBracketY = 108, kPanelY0 = 114, kPanelY1 = 248;
    constexpr int kSepTop = 101, kSepBottom = 251;                    // separators: dark at y, light at y+1
    constexpr int kSafeX0 = 14, kSafeX1 = 385;                        // nothing outside (Bigfoot's cheeks)
    constexpr Rect kKnobArea{14, 103, 385, 250};                      // every knob footprint/hit box lies inside
    constexpr Rect kBezel{18, 8, 381, 97};                            // fill/bevel(18, 8, 364, 90)
    constexpr Rect kScreen{24, 14, 375, 91}, kTitle{28, 16, 163, 41}, kPreset{168, 15, 371, 41};
    constexpr Rect kDisplay{28, 48, 263, 87}, kReadout{270, 48, 371, 87};
    constexpr Rect kDisplayL{28, 48, 143, 87}, kDisplayR{148, 48, 263, 87}; // two-panel variant
    constexpr int kHeaderDivY = 44, kReadoutDivX = 266;
    constexpr int kStripTextY = 257;
}

// ---------------------------------------------------------------- knob panel sections
struct PanelStyle {         // engraving / framing colours for the knob panel and the bottom strip
    uint32_t ink = 0, inkHi = 0;  // engraved text (section titles, wordmark)
    uint32_t bracket = 0;         // section bracket lines (ink at ~50 %)
    uint32_t grooveLo = 0, grooveHi = 0; // separators (101/102, 251/252) and section dividers
    uint32_t shadow = 0;          // bottom-strip text drop shadow (material's dark colour)
    uint32_t accent = 0;          // version number in the wordmark
    // the cursive zvelta mark; kAuto = derived from accent / ink and the case colour under it
    static constexpr uint32_t kAuto = 0xFFFFFFFF;
    uint32_t brand = kAuto, brandHi = kAuto, brandShadow = kAuto;
    bool brandClear = true;       // old decoration found inside kMarkBox is painted over; false = leave it
};

struct Section { const char* title; int col0, col1; };   // inclusive column span (1..6)

// Title strip + brackets + vertical grooves where two sections meet (call while painting the panel).
void drawSections(Canvas& c, const Section* s, int n, const PanelStyle& ps);
// Horizontal separator (dark line at y, light at y+1) across the safe area x 8..391.
void drawSeparator(Canvas& c, int y, const PanelStyle& ps);

// ---------------------------------------------------------------- CRT
// 1-bit-ish sprite: '#' bright, '+' mid, '-' dim, anything else transparent. At most 24 x 14.
struct Sprite { const char* const* rows; int w, h; };

// Bezel (18,8,364,90), screen kScreen, header divider (y 44) and readout divider (x 266).
void drawCrtScreen(Canvas& c, const CrtStyle& s);
// Title zone: name 2x at (28,18), optional sprite after it, optional descriptor 1x dim at (28,34).
// Returns the x where the sprite goes (28 + nameW + 4) so a plugin can draw its own animated one there;
// returns -1 if a sprite of that width would not fit before x 163.
int drawCrtHeader(Canvas& c, const char* name, const char* descriptor, const Sprite* sprite, const CrtStyle& s,
                  int spriteYOffset = 0);
// Preset selector frame (168,15)-(371,41). index is 0-based (shown 1-based). hot: 0 none, 1 prev, 2 name, 3 next.
void drawPresetSelector(Canvas& c, const char* category, int index, int count, const char* name, bool modified,
                        const CrtStyle& s, int hot = 0);
// 0 = none, 1 = prev arrow, 2 = name (open list), 3 = next arrow
int hitPresetSelector(int x, int y);
// One dim 1x label in the top-left corner of a display panel (keeps it readable over traces).
void drawPanelLabel(Canvas& c, const Rect& panel, const char* label, const CrtStyle& s);

// ---------------------------------------------------------------- bottom strip
struct StripLed { const char* label; uint32_t on; bool lit = true; };
typedef void (*BadgeFn)(Canvas& c, int x, int y);   // graphic only, at most 30 x 9 at (x, y)

// Retired: the zvelta mark lives where the vents were. Does nothing (kept so old editors compile).
void drawVents(Canvas& c, uint32_t dark, uint32_t light);
constexpr Rect kMarkBox{19, 253, 77, 268};   // the mark's hit box; keep it free of decoration
// Separator at 251/252, the zvelta mark at the left (kMarkBox), wordmark "NAME V1.2" at x 84 (version = major.minor of `version`),
// badge 8 px after it, LEDs right-aligned to x 379. Returns the x right after the badge area.
int drawBottomStrip(Canvas& c, const char* name, const char* version, BadgeFn badge, const StripLed* leds, int n,
                    const PanelStyle& ps);

// ---------------------------------------------------------------- window size and user settings
// Scales relative to the 400 x 270 canvas: 1, 1.5, 2, 2.5, 3, 4. PluginCore::editorSize() is always at 2.
float preferredScale();               // the user's saved choice (default 2)
void  setPreferredScale(float s);
void  scaledSize(int& w, int& h);     // editorSize() result (scale 2) -> size at preferredScale()
void  constrainSize(int& w, int& h);  // any size -> exact size of the nearest supported scale
bool  animationEnabled();             // the user's saved choice (default on); editors use Editor::animated()
void  setAnimationEnabled(bool on);

struct EditorHost { virtual ~EditorHost() {} virtual bool requestResize(int w, int h) = 0; };  // implemented by each wrapper

// Undo ring and A/B snapshots. A wrapper may keep the pointer from Editor::session() and give it to the next
// editor of the same plugin instance (setSession before open), so both survive closing the window.
struct EditorSession {
    struct State { int program = 0; std::vector<float> v; };
    struct Step { State before, after; int param = -1; unsigned frame = 0; }; // param >= 0: only that one changed
    std::vector<Step> undo;
    size_t pos = 0;                 // steps [0, pos) are done, [pos, size) can be redone
    State ab[2];                    // v empty = never used
    int slot = 0;
};

enum : unsigned { kModShift = 1, kModCtrl = 2 };             // modifier bits of the mouse events
enum class CursorKind : uint8_t { Arrow, Hand, Drag };

class Editor {
public:
    Editor(PluginCore* core, int canvasW, int canvasH, int scale = 2);
    virtual ~Editor();
    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;

    void setHost(EditorHost* h) { host_ = h; }
    bool open(void* parent);              // HWND on Windows, X11 Window id cast to void* on Linux
    void close();                         // ends a running gesture first; safe to call twice
    int  pollFd() const;                  // X11 connection fd; -1 on Windows / when closed
    void onFdReadable();                  // X11: handle all pending events. No-op on Windows
    void onTick();                        // X11: one ~30 Hz frame + pending events + repaint. No-op on Windows
    void setScale(float s);               // 1, 1.5, 2, 2.5, 3, 4 (snapped); resizes the child window if open
    float scale() const { return (float)s2_ * 0.5f; }
    bool resizeTo(int w, int h);          // host-driven: largest supported scale that fits
    int width() const { return cv_.w * s2_ / 2; }
    int height() const { return cv_.h * s2_ / 2; }

    // True while decorative animation may run. Follows the user's ANIMATION switch once the window is open;
    // always true without a window, where frame_ only moves when a test moves it.
    bool animated() const { return !live_ || animationEnabled(); }

    std::shared_ptr<EditorSession> session() const { return session_; }
    void setSession(std::shared_ptr<EditorSession> s) { if (s) session_ = std::move(s); }

    // ---- tests / screenshots
    // render one frame into the upscaled buffer (0x00RRGGBB, width() x height())
    const std::vector<uint32_t>& renderFrame();
    // pretend the mouse rests at canvas (x, y) long enough to show its tooltip
    // (showTip = false: hover only, e.g. to see a knob's active state and the readout)
    void simulateHover(int x, int y, bool showTip = true);
    // mouse input at canvas coordinates, exactly the path a real event takes
    void simulatePress(int x, int y, unsigned mods = 0, bool doubleClick = false);
    void simulateMove(int x, int y, unsigned mods = 0);
    void simulateRelease();
    void simulateRightClick(int x, int y);
    void simulateWheel(int x, int y, float notches, unsigned mods = 0);
    int controlUnder(int x, int y) { return hitKnob(x, y) < 0 ? controlAt(x, y) : -1; } // the parameter of an own control, see there
    void simulateTicks(int n) { while (n-- > 0) evTick(); }

    // ---- overlays (one at a time)
    void openBrowser();                   // preset list; category of the current preset is shown
    void openPanel();                     // the zvelta panel
    void closeOverlay();
    bool browserOpen() const { return overlay_ == Overlay::Browser; }
    bool panelOpen() const { return overlay_ == Overlay::Panel; }
    // hit areas for tests: preset p in the browser / a panel button; x0 > x1 if it is not visible
    enum PanelItem { kPanelSize100, kPanelSize150, kPanelSize200, kPanelSize250, kPanelSize300, kPanelSize400, kPanelAnimOn,
                     kPanelAnimOff, kPanelA, kPanelB, kPanelCopy, kPanelUndo, kPanelRedo, kPanelRandomize, kPanelReset,
                     kPanelClose, kPanelItems };
    Rect browserRow(int preset) const;
    Rect panelItem(PanelItem i) const;

    // shiftLatch (momentary buttons only, opt-in): Shift-click latches the button on (the release does not
    // reset it) and a plain click on a latched button unlatches it, like a tap-to-latch footswitch.
    struct Knob { int param, cx, cy; KnobSize size = KnobSize::Standard; bool momentary = false; bool shiftLatch = false; };
    const std::vector<Knob>& knobs() const { return knobs_; }
    Rect knobHitBox(size_t i) const;      // canvas coords, inclusive
    Rect knobFootprint(size_t i) const;   // label .. LCD, ring included

    // ---- actions of the panel (also callable from plugin code); all go through guiBegin/guiSet/guiEnd
    bool canUndo() const { return session_->pos > 0; }
    bool canRedo() const { return session_->pos < session_->undo.size(); }
    void undo();
    void redo();
    void selectAB(int slot);              // 0 = A, 1 = B; the other slot keeps what you leave
    void copyAB();                        // active slot -> the other one
    bool canRandomize() const;            // at least 6 panel knobs and one that may move
    void randomize();                     // moves the sound knobs a little around where they are

protected:
    std::vector<Knob> knobs_;
    Rect crt_{-1, -1, -2, -2};   // area that gets the CRT look (canvas coords); migrated plugins: layout::kScreen
    PluginCore* core_;
    Canvas cv_;
    int drag_ = -1, hover_ = -1;
    int shown_ = -1;             // param last touched/hovered (for readouts)
    unsigned frame_ = 0;         // increments at ~30 Hz
    // tooltip texts of the preset selector (prev / name / next); plugins may replace any of them
    const char* presetTip_[3];
    bool acceptFiles_ = false;   // set in the constructor by editors that override fileDropped()

    virtual void paint(Canvas& c) = 0;
    // non-knob clicks in canvas coords; return true if handled
    virtual bool onClick(int x, int y, bool doubleClick) { (void)x; (void)y; (void)doubleClick; return false; }
    virtual bool clickableAt(int x, int y) { (void)x; (void)y; return false; }
    // The parameter that an own control at (x, y) stands for, -1 = none: right-click resets it and the wheel moves it
    // like a knob's (one gesture, one undo step). Clicks still go to onClick().
    virtual int controlAt(int x, int y) { (void)x; (void)y; return -1; }
    // a file was dropped on the window (absolute path, UTF-8); return true if it was used. GUI thread; Windows and X11.
    virtual bool fileDropped(const char* utf8Path) { (void)utf8Path; return false; }
    // Hover help. Default: a knob shows its parameter name + ParamInfo::help, and the preset selector
    // (once drawPresets() is used) its three tips. Override to add tips for your own areas and call
    // Editor::tooltipAt() for the rest.
    virtual bool tooltipAt(int x, int y, const char*& title, const char*& text);
    // What the tooltip of (x, y) must not cover, e.g. the display it talks about: it opens beside this area, if there
    // is room. Default: x0 > x1 = nothing.
    virtual Rect tipKeepOut(int x, int y) { (void)x; (void)y; return {0, 0, -1, -1}; }
    // drawn after each knob by drawKnobs() (custom caps: use knobGeom(k.size).cap)
    virtual void drawKnobCap(Canvas& c, const Knob& k, float v) { (void)c; (void)k; (void)v; }
    // '*' next to the preset index. Default: any param differs from the stored factory program.
    virtual bool presetModified() const;
    // Value a mouse drag sets on a knob (v already clamped to 0..1; fine = Shift held). Default: v unchanged.
    // Override for detents, e.g. snapping a pitch knob to semitones. Wheel and automation are not affected.
    virtual float dragValue(int param, float v, bool fine) { (void)param; (void)fine; return v; }
    // A selector whose stepCount is finer than its list (the host's grid keeps room for later entries), or whose order
    // on the panel is another one: how many entries the mouse chooses from, the entry of a value and the value of an
    // entry. One wheel notch = one entry and a drag crosses them at the speed of a parameter with that many steps
    // (without dragValue()). entries() 0 = the parameter's own steps.
    virtual int entries(int param) const { (void)param; return 0; }
    virtual int entryOf(int param, float v) const;
    virtual float entryValue(int param, int entry) const;

    // ---- presets: what the selector arrows, the browser and RESET do. Override when choosing a preset is
    // more than guiProgram(), e.g. to keep the user's volume or to write only one parameter.
    virtual void loadPreset(int p) { core_->guiProgram(p); }
    virtual int currentPreset() const { return core_->currentProgram(); }
    virtual void resetToPreset() { loadPreset(currentPreset()); }
    // one line about a preset for the browser's footer (nullptr = none; at most 56 characters are shown)
    virtual const char* presetInfo(int p) const { (void)p; return nullptr; }
    // may RANDOMIZE move this parameter? Default: continuous panel knobs that are no level / output / mix control.
    virtual bool randomizable(int param) const;

    // ---- knob placement on the shared grid
    void addKnob(int param, int cx, int cy, KnobSize size = KnobSize::Standard);
    void addHero(int param, int col);                       // vertically centred hero in column col
    void addPair(int col, int topParam, int bottomParam);   // standard top / bottom (-1 = empty)
    void addSmall(int topParam, int bottomParam);           // OUTPUT column C6: wet amount / level
    // on/off button for a stepCount==1 param. momentary: on while the mouse is held (e.g. a MAGIC/kill switch),
    // otherwise each click toggles. Place it like a Small knob (row y kSmallTop/kSmallBottom or any free spot).
    // shiftLatch: see Knob::shiftLatch (momentary only).
    void addButton(int param, int cx, int cy, bool momentary = false, bool shiftLatch = false);
    void addTriangle(int col0, int col1, std::initializer_list<int> params); // odd counts in a section

    void drawKnobs(const KnobStyle& s);
    // Value to draw for knobs_[i]: glides to its parameter after a preset change or undo, follows a drag exactly.
    // Equal to core_->param() without a window. drawKnobs() uses it; use it if you call gui::drawKnob yourself.
    float knobValue(size_t i) const;
    // `s` with the LCD lit up for a moment after the value of knobs_[i] changed (drawKnobs() does this itself)
    KnobStyle knobStyle(size_t i, const KnobStyle& s) const;
    // Paint an expensive static background once: draw(Canvas&) runs on the first call and when `key` changes,
    // afterwards the picture is copied. Call it first in paint(); it replaces the whole canvas.
    template <class F> void background(Canvas& c, F draw, unsigned key = 0) {
        if (bg_.size() != c.px.size() || bgKey_ != key) { draw(c); bg_ = c.px; bgKey_ = key; }
        else c.px = bg_;
    }
    // Preset selector from the core's programs (category, index, name, modified '*'). Also turns on the
    // built-in click handling (arrows step, name opens the browser), hand cursor and tooltips.
    void drawPresets(Canvas& c, const CrtStyle& s, const char* category = nullptr);
    // Readout column (x 270..371): the active knob (hovered/dragged, held 1.5 s) or the idle status
    // lines (up to 3, nullptr = skip) and a meter row with peak hold (meterLabel nullptr = no meter, level 0..1).
    void drawReadout(Canvas& c, const char* const* idleLines, int nIdle, const char* meterLabel, float meterLevel,
                     const CrtStyle& s);
    // param the readout shows right now, or -1 (idle)
    int readoutParam() const;
    // Opens (or closes) the preset browser. Presets are loaded later through loadPreset(), so there is nothing
    // to wait for: always returns false. (It used to run a native popup menu.)
    bool presetMenu();
    int hitKnob(int x, int y) const;
    bool knobActive(int k) const { return drag_ == k || (drag_ < 0 && hover_ == k); }
    // canvas position of the mouse, false while it is outside the window or over an overlay
    bool mouseAt(int& x, int& y) const;

private:
    friend struct NativeWindow;            // gui_win32.cpp / gui_x11.cpp
    enum class Overlay : uint8_t { Closed, Browser, Panel };
    using State = EditorSession::State;

    // ---- platform side
    void* native_ = nullptr;
    EditorHost* host_ = nullptr;
    std::shared_ptr<bool> alive_;          // false once destroyed: a host callback may delete the editor
    bool live_ = false;                    // a window is (or was just) open
    void nativeResize();                   // window to width() x height() (platform file)
    void opened();                         // called by open() / close() of the platform file
    void closing();
    int toCanvas(int p) const { return p >= 0 ? p * 2 / s2_ : -1 - (-p * 2 - 1) / s2_; }

    // ---- events in output pixels
    void evDown(int px, int py, unsigned mods, bool dbl);
    void evRight(int px, int py);
    void evMove(int px, int py, unsigned mods);
    void evUp();                           // also when the mouse grab is lost
    void evLeave();
    bool evWheel(int px, int py, float notches, unsigned mods); // false: nothing of ours is there, the host may scroll its view
    void evTick();
    CursorKind cursorAt(int px, int py);
    bool dragging() const { return drag_ >= 0; }

    // ---- output
    int s2_;                               // scale x 2
    std::vector<uint32_t> out_, prev_;     // upscaled frame, canvas it was made from
    bool allDirty_ = true;
    int dirty0_ = 1 << 30, dirty1_ = -1;   // output rows changed since takeDirty()
    bool takeDirty(int& y0, int& y1);
    void resizeOutput();
    void upscale();
    std::vector<uint32_t> bg_;
    unsigned bgKey_ = 0;
    struct Crt {                           // look-up tables of one CRT area
        Rect r{0, 0, -1, -1};
        int s2 = 0;
        std::vector<uint8_t> vig, sheen;
        std::vector<int> gi;
        std::vector<int16_t> gw;
    } crtT_[2];
    std::vector<uint32_t> glowA_, glowB_, glowRow_, glowH_[2];
    std::vector<uint8_t> rowDirty_;
    void plainRect(const Rect& r);         // upscale canvas area r without effects
    void crtPass(Crt& t, const Rect& r, int visY0, int visY1, const Rect& hole1, const Rect& hole2, const CrtStyle& s, int boot);
    struct Mark { float unit = 0, reveal = -1; int w = 0, h = 0; std::vector<uint8_t> cov; } mark_, logo_;
    static void rasterMark(Mark& m, float unit, float w, float h, float reveal);
    uint32_t markKey_ = 0;
    bool markHot_ = false;
    unsigned glint_ = 0;                   // frame the glint started (0 = none)
    int glintPhase() const;                // -1 = none
    void drawMark(const Rect& hole1, const Rect& hole2);
    void drawLogo(int visY0);
    unsigned bootAt_ = 0;
    int bootPhase() const;                 // frames since power-on, -1 = done
    bool inOverlay(int x, int y) const { return overlay_ != Overlay::Closed && overlayRect().contains(x, y); }

    // ---- mouse and gestures
    int mouseX_ = -1, mouseY_ = -1;        // canvas coords, -1 = outside
    const char* tipText_ = nullptr;        // tooltip target currently hovered
    unsigned tipSince_ = 0;
    bool tipHidden_ = false;               // a click hides the tip until the target changes
    Rect tipRect_{0, 0, -1, -1};
    bool presetsOn_ = false;               // drawPresets() was used: toolkit handles the selector
    int lastShown_ = -1;
    unsigned shownFrame_ = 0;
    int dragY_ = 0;
    float dragV_ = 0.f;                    // unsnapped drag position (0..1 over the entries of a selector)
    int wheelParam_ = kNoWheel;            // wheel gesture kept open until the wheel rests
    static constexpr int kNoWheel = -1, kWheelPreset = -2;
    float wheelAcc_ = 0.f;
    unsigned wheelFrame_ = 0;
    State before_;                         // state when the current gesture began
    void beginWheel(int param);
    int wheelSteps(float notches);         // whole notches so far; fine-grained wheels and touchpads add up first
    void endWheel();
    void setKnob(int param, float v);      // one complete gesture incl. undo step
    bool presetClick(int x, int y, bool doubleClick);
    bool findTip(int x, int y, const char*& title, const char*& text);
    void drawTooltip();

    struct Fx { float shown = 0, last = 0, flash = 0; };
    std::vector<Fx> fx_;
    LevelMeter meter_;
    unsigned meterFrame_ = ~0u;

    // ---- undo, A/B
    std::shared_ptr<EditorSession> session_;
    State snapshot() const;
    void apply(const State& s, const State& from, int onlyParam);
    void record(State&& before, int param);

    // ---- overlays
    Overlay overlay_ = Overlay::Closed;
    unsigned overlayAt_ = 0;
    float overlayOpenness() const;
    Rect overlayRect() const;
    bool overlayClick(int x, int y, bool dbl);
    void drawBrowser(Canvas& c);
    void drawPanel(Canvas& c);
    struct Cat { const char* name; int count; };
    std::vector<Cat> cats_;                // empty = flat list
    int cat_ = -1, scroll_ = 0, browserCur_ = -1; // cat_ -1 = ALL
    int rows_ = 8;                         // rows of the open browser
    bool info_ = false;                    // it has a footer line
    std::vector<int> list_;                // presets shown
    void fillList();
    void showCurrent();
    int listCols() const;
    int listRows() const { return rows_; }
    int maxScroll() const { return std::max(0, (int)list_.size() - listCols() * rows_); }
    Rect overlayScreen() const;            // overlayRect() without its frame
    static constexpr int kBrowserSplit = 112;   // categories left of it
    Rect catRow(int i) const;              // -1 = ALL
    const char* notice_ = nullptr;         // message in the panel's last line
    float wantScale_ = 0.f;                // SIZE click, carried out by the next tick
    Rng rng_;
};

} // namespace gui
