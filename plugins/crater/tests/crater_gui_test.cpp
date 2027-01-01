// The editor. Pictures go to the current directory as Crater_gui*.bmp.
#include "crater_test_kit.h"

#include "crater_editor.h"

namespace crater_test {
namespace {
struct Win {
    Host h;
    std::unique_ptr<CraterEditorBase> e;
    explicit Win(bool offline = true) : h(48000, offline), e(static_cast<CraterEditorBase*>(h.core->createEditor())) {}
    static gui::Rect cell(int note) { return mapCell(note); }
    std::vector<uint32_t> look() { return e->renderFrame(); }
    // average colour distance of a canvas rectangle between two frames
    double diff(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b, gui::Rect r) const {
        double s = 0; int n = 0;
        const int w = e->width(), k = w / 400;
        for (int y = r.y0 * k; y <= r.y1 * k; ++y) for (int x = r.x0 * k; x <= r.x1 * k; ++x, ++n)
            for (int c = 0; c < 24; c += 8) s += std::abs((int)(a[(size_t)(y * w + x)] >> c & 255) - (int)(b[(size_t)(y * w + x)] >> c & 255));
        return s / n;
    }
    void save(const char* path) { TK_CHECK(tk::writeBmp(path, e->renderFrame().data(), e->width(), e->height()), "can't write %s", path); }
};
constexpr gui::Rect kMoonRect{231, 47, 371, 80}, kMarkRect{20, 253, 76, 267};
GuiState allReady() { GuiState g; for (auto& s : g.s) s.status = SoundStatus::Ready; return g; }
void hit(GuiState& g, int note, int vel) { const int i = soundForNote(note); g.s[(size_t)i].hits = ((g.s[(size_t)i].hits >> 8) + 1) << 8 | (uint32_t)vel; g.last = i; }
void coming(GuiState& g, int note, float u, int bar) { const int i = soundForNote(note); g.s[(size_t)i].landing = u; g.s[(size_t)i].bar = bar; }
void run(Win& w, GuiState& g, int frames) { w.e->setView(&g); w.e->step(frames); }

void behaviour() {
    {   // the family's own checks
        Host h;
        TK_CHECK(tk::checkKnobLayout(h.core.get()) == 0, "knob layout problems (see above)");
        TK_CHECK(tk::knobsWithoutHelp(h.core.get()) == 0, "%d parameters without help text", tk::knobsWithoutHelp(h.core.get()));
        std::unique_ptr<gui::Editor> e(h.core->createEditor());
        int count[kNumParams] = {};
        for (const auto& k : e->knobs()) ++count[k.param];
        for (int p = 0; p < kNumParams; ++p) TK_CHECK(count[p] == 1, "parameter %d has %d controls", p, count[p]);
        int w = 0, hh = 0; h.core->editorSize(w, hh);
        TK_CHECK(w == 800 && hh == 540 && e->width() == w && e->height() == hh, "window size %d x %d", w, hh);
    }
    {   // every sound has its own readable picture, every free key is empty, and every cell answers
        Win w; GuiState g = allReady();
        run(w, g, 1);
        const auto a = w.look();
        std::vector<std::vector<uint32_t>> pics;
        for (int n = kFirstNote; n < kFirstNote + kNumNotes; ++n) {
            const gui::Rect r = Win::cell(n);
            std::vector<uint32_t> p; int ink = 0;
            const int W = w.e->width();
            for (int y = r.y0; y <= r.y1; ++y) for (int x = r.x0 + 1; x < r.x1; ++x) {
                const uint32_t c = a[(size_t)(y * 2 * W + x * 2)];
                p.push_back((c >> 8 & 255) > 0x48 || (c >> 16 & 255) > 0x80); ink += (int)p.back();
            }
            if (soundForNote(n) < 0) { TK_CHECK(ink == 0, "free key %d has %d lit pixels", n, ink); continue; }
            TK_CHECK(ink >= 12, "the picture of note %d has only %d lit pixels", n, ink);
            for (const auto& q : pics) TK_CHECK(q != p, "note %d looks like another sound", n);
            pics.push_back(p);
        }
        TK_CHECK((int)pics.size() == numSounds(), "%d pictures for %d sounds", (int)pics.size(), numSounds());
    }
    {   // a click plays the key, a free key does nothing; MIDI lights the cell by velocity
        Win w(false);
        TK_CHECK(w.h.engine().waitReady(60), "never ready");
        const gui::Rect r = Win::cell(kClassic);
        const auto idle = w.look();
        TK_CHECK(w.e->click(r.x0 + 4, r.y0 + 4), "the click was not taken");
        TK_CHECK(!w.e->click(Win::cell(37).x0 + 4, Win::cell(37).y0 + 4), "a free key took a click");
        w.h.run(24000, {});
        TK_CHECK(w.h.last(0.01f) > 0, "the click made no sound");
        TK_CHECK(w.h.engine().hits[(size_t)soundForNote(kClassic)].load() == (1u << 8 | 100u), "not one note at velocity 100");
        w.e->step(1);
        const gui::Rect edge{r.x0, r.y0 + 1, r.x0 + 1, r.y1 - 1};    // beside the picture
        const double loud = w.diff(idle, w.look(), edge);
        TK_CHECK(loud > 60, "the cell does not flash (%.0f)", loud);
        Win q(false); q.h.engine().waitReady(60); const auto qi = q.look();
        q.h.run(512, {{0, kClassic, 20}}); q.e->step(1);
        const double soft = q.diff(qi, q.look(), edge);
        TK_CHECK(soft > 8 && soft < 0.75 * loud, "velocity 20 flashes %.0f, 100 flashes %.0f", soft, loud);
        q.e->step(60);
        const double later = q.diff(qi, q.look(), {r.x0, r.y0, r.x1, r.y1 - 1});
        TK_CHECK(later < 2, "the flash stays (%.1f)", later);
    }
    {   // the way to the bar, from the real engine: it grows, names the right bar, and ends on it
        Win w;
        w.h.ppq = 9.0; w.h.bpm = 120;                        // bar 3, beat 2; the swell lands on bar 4 after 3 beats
        float before = 0; bool seen = false; int bar = 0;
        w.h.run(256, {{9.0, kRevBomb, 100}});
        for (int k = 0; k < 40; ++k) {
            const GuiState g = readGuiState(w.h.engine());
            const auto& s = g.s[(size_t)soundForNote(kRevBomb)];
            if (s.landing >= 0) { TK_CHECK(s.landing >= before, "progress runs backwards"); before = s.landing; bar = s.bar; seen = true; }
            const double beats = (w.h.ppq - 9.0) / 3.0;
            if (beats < 0.99) TK_CHECK(std::fabs(s.landing - beats) < 0.02, "progress %.3f at %.3f of the way", s.landing, beats);
            else if (beats > 1.01) TK_CHECK(s.landing < 0, "still pending after the bar line");
            w.h.run(2400, {});
        }
        TK_CHECK(seen && bar == 4 && before > 0.9f, "bar %d, progress up to %.2f", bar, before);
        w.h.run(256, {{w.h.ppq, kAir, 100}}); w.h.playing = false; w.h.run(4096, {});
        TK_CHECK(readGuiState(w.h.engine()).s[(size_t)soundForNote(kAir)].landing < 0, "a stopped transport leaves a riser pending");
        w.h.core->reset();
        for (const auto& s : readGuiState(w.h.engine()).s) TK_CHECK(s.landing < 0, "pending after reset");
    }
    {   // snare: a dropped WAV is loaded and used, other files are refused, a missing one is shown
        const std::string snare = writeTestSnare("gui snare \xC3\xA4.wav", 44100, 16);
        Win w(false);
        TK_CHECK(!w.e->drop("C:/x/kick.mp3") && w.h.core->param(P_SNARE) < 0.5f, "took an mp3");
        TK_CHECK(!w.e->drop("") && !w.e->drop(nullptr), "took nothing at all");
        TK_CHECK(w.e->drop(snare.c_str()), "refused a WAV");
        waitFor([&] { w.e->step(1); return w.h.engine().snareStatus() == SnareStatus::Yours; }, 3000);
        TK_CHECK(w.h.engine().snareStatus() == SnareStatus::Yours && w.h.core->param(P_SNARE) > 0.5f, "the snare is not in use");
        TK_CHECK(!w.e->drop("gone.wav") && w.h.engine().snareStatus() == SnareStatus::Yours && w.h.engine().snarePath() == snare, "an unreadable WAV throws the working snare away");
        w.h.engine().setSnarePath("gone.wav");                                 // as from a saved song
        waitFor([&] { return w.h.engine().snareStatus() == SnareStatus::Missing; }, 3000);
        const auto a = w.look(); w.e->step(12); const auto b = w.look();
        TK_CHECK(w.diff(a, b, {372, 257, 379, 263}) > 20 || w.diff(b, (w.e->step(6), w.look()), {372, 257, 379, 263}) > 20, "the SNARE light does not blink");
    }
    {   // the same notes give the same picture; the picture rests on frames, not on a clock; the mark's corner stays free
        std::vector<uint32_t> px[2], quiet;
        for (auto& p : px) {
            Win w; GuiState g = allReady();
            run(w, g, 3); quiet = w.look();
            hit(g, 38, 120); run(w, g, 9); hit(g, 48, 90); coming(g, 60, 0.4f, 9); coming(g, 74, 0.8f, 5); run(w, g, 40);
            p = w.look();
            for (int i = 0; i < 5; ++i) TK_CHECK(w.look() == p, "painting again changes the picture");
            TK_CHECK(w.diff(quiet, p, kMarkRect) == 0, "something moves in the corner of the zvelta mark");
            TK_CHECK(w.diff(quiet, p, kMoonRect) > 1, "nothing happens on the moon");
        }
        TK_CHECK(px[0] == px[1], "two runs differ");
    }
    {   // craters fill in again, and nothing ever leaves the moon's window
        Win w; GuiState g = allReady();
        run(w, g, 2); const auto a = w.look();
        for (int k = 0; k < 40; ++k) { hit(g, 36 + (k * 7) % 60 == 37 ? 38 : (soundForNote(36 + (k * 7) % 60) >= 0 ? 36 + (k * 7) % 60 : 45), 127); run(w, g, 2); }
        const auto b = w.look();
        TK_CHECK(w.diff(a, b, {100, 253, 240, 268}) == 0 && w.diff(a, b, {14, 121, 180, 250}) == 0 && w.diff(a, b, {28, 15, 160, 43}) == 0, "the storm leaves its window");
        const double full = w.diff(a, b, {kMoonRect.x0, 62, kMoonRect.x1, 80});
        run(w, g, 1100); const double after = w.diff(a, w.look(), {kMoonRect.x0, 62, kMoonRect.x1, 80});
        TK_CHECK(full > 12 && after < 0.12 * full + 1, "40 hits change the ground by %.1f, 37 s later still by %.1f", full, after);
    }
    {   // the tooltip of any key or row leaves the map, the moon and the readout in view
        Win w; GuiState g = allReady();
        run(w, g, 2);
        int covered = 0;
        for (int n = 36; n <= 95; ++n) {
            const gui::Rect r = Win::cell(n);
            w.e->simulateMove(395, 100); w.look();          // free keys share one text: its tooltip would just move along
            w.e->simulateMove(r.x0 + 4, r.y0 + 4); w.look(); const auto a = w.look();     // the key is lit, no tooltip yet
            w.e->simulateHover(r.x0 + 4, r.y0 + 4); const auto b = w.look();
            TK_CHECK(w.diff(a, b, {14, 111, 385, 250}) > 0, "key %d has no tooltip below the map", n);
            covered += w.diff(a, b, {71, 48, 226, 102}) > 0.5 || w.diff(a, b, {231, 83, 371, 108}) > 0.5;
        }
        TK_CHECK(covered == 0, "%d tooltips cover the map or the readout", covered);
    }
    {   // somebody comes by, and survives a bomb
        Win w; GuiState g = allReady();
        run(w, g, 1);
        TK_CHECK(w.e->visitor() == 0 && w.e->click(353, 53), "the Earth does not answer");
        run(w, g, 60); hit(g, 45, 127); run(w, g, 60);
        TK_CHECK(w.e->visitor() == 1, "the visitor is gone");
        w.save("Crater_gui_visitor.bmp");
        run(w, g, 900);
        TK_CHECK(w.e->visitor() == 2, "no flag");
    }
}
void frameCost() {   // while everything moves (30 frames a second)
    Win w; GuiState g = allReady();
    double best = 1e9;
    for (int k = 0; k < 6; ++k) {
        for (int n : {36, 48, 84, 45}) hit(g, n, 127);
        coming(g, 60, 0.9f, 3); coming(g, 72, 0.7f, 3); coming(g, 63, 0.8f, 3);
        w.e->setView(&g);
        const tk::CpuTimer t; w.e->step(30); best = std::min(best, t.seconds() * 1000 / 30);
    }
    std::printf("  a busy frame takes %.2f ms\n", best);
    TK_CHECK(best < 8, "a frame takes %.1f ms", best);
}
void pictures() {
    {
        Win w; GuiState g = allReady();
        run(w, g, 30); w.save("Crater_gui.bmp");
        hit(g, 38, 124); run(w, g, 3); w.save("Crater_gui_hit.bmp");
        run(w, g, 7); hit(g, 53, 100); run(w, g, 5); hit(g, 84, 110); run(w, g, 4); g.peak = 0.5f; run(w, g, 1); w.save("Crater_gui_playing.bmp");
        g.peak = 0; run(w, g, 60); w.save("Crater_gui_after.bmp");
        w.e->simulateHover(50, 160, false); w.save("Crater_gui_knob.bmp");
        w.e->simulateHover(208, 160); w.save("Crater_gui_tooltip.bmp");
    }
    {
        Win w; GuiState g = allReady();
        w.h.set(P_KEY, 6.f / 11.f);
        run(w, g, 10); hit(g, 60, 110); coming(g, 60, 0.01f, 33);
        for (int k = 1; k <= 62; ++k) { coming(g, 60, (float)k / 100.f, 33); run(w, g, 2); }
        hit(g, 74, 110); for (int k = 0; k <= 20; ++k) { coming(g, 60, 0.62f + 0.01f * (float)k, 33); coming(g, 74, 0.02f * (float)k, 33); run(w, g, 1); }
        w.save("Crater_gui_pending.bmp");
        const gui::Rect r = Win::cell(74);
        w.e->simulateHover(r.x0 + 5, r.y0 + 5); w.save("Crater_gui_key_tooltip.bmp");
    }
    {
        Win w; GuiState g = allReady();
        w.h.set(P_SNARE, 1);
        for (int i = 0; i < numSounds(); ++i) if (sound(i).deps & D_SNARE) g.s[(size_t)i].status = SoundStatus::Rendering;
        g.pending = 14; g.snare = SnareStatus::Missing; run(w, g, 4); g.pending = 5; run(w, g, 4);
        w.save("Crater_gui_missing.bmp");
        g = allReady(); g.snare = SnareStatus::Missing; hit(g, 38, 90); run(w, g, 30);
        w.e->simulateHover(360, 260); w.save("Crater_gui_missing_tooltip.bmp");
    }
}
} // namespace

void guiSections() {
    if (tk::section("gui")) { behaviour(); pictures(); }
    if (canDrop() && tk::section("drop")) dropSection();
    if (tk::section("gui-cpu", 1, tk::Exclusive)) frameCost();
}

} // namespace crater_test
