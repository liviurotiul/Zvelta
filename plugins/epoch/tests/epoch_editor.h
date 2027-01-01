// The editor (included by epoch_test.cpp after its helpers): ERA switch, ECHO TIME field, display taps, painting.

void editorChecks() {
    struct Count : HostLink {
        int open = 0, bad = 0, edits = 0;
        void beginEdit(int) override { ++open; ++edits; }
        void performEdit(int, float) override { bad += open <= 0; }
        void endEdit(int) override { --open; }
    };
    if (tk::section("editor")) {
        Count host;
        std::unique_ptr<PluginCore> c(createPluginCore());
        c->host = &host;
        c->prepare(sr, 512);
        std::unique_ptr<gui::Editor> e(c->createEditor());
        e->renderFrame();
        const auto click = [&](int x, int y) { e->simulatePress(x, y); e->simulateRelease(); e->simulateTicks(1); };
        // ERA: the row you click, once, as one undoable edit
        click(47, 229);
        TK_CHECK(c->param(pEra) == 0.0f && host.edits == 1, "click on CLASSIC: ERA %.2f, %d edits", c->param(pEra), host.edits);
        click(47, 229);
        TK_CHECK(host.edits == 1, "a click on the active era sent an edit");
        e->undo();
        TK_CHECK(c->param(pEra) == 1.0f, "undo of ERA");
        // ECHO TIME: right half forwards, left half back, all the way round
        const int tx = 308, ty = 178, before = host.edits;
        for (int k = 1; k <= kNumEchoTimes; ++k) {
            click(tx + 15, ty);
            TK_CHECK(std::fabs(c->param(pEchoTime) * (kNumEchoTimes - 1) - (float)(k % kNumEchoTimes)) < 1e-3f, "echo time forwards, step %d: %.3f", k, c->param(pEchoTime));
        }
        click(tx - 15, ty);
        TK_CHECK(std::fabs(c->param(pEchoTime) - 1.0f) < 1e-4f, "echo time back from PATCH: %.3f", c->param(pEchoTime));
        e->undo();
        TK_CHECK(c->param(pEchoTime) == 0.0f, "undo of the echo time");
        // the wheel: one notch = one note value; up on ERA goes to the upper row, CLASSIC. Right-click: back to the default
        for (int k = 1; k < kNumEchoTimes; ++k) {
            e->simulateWheel(tx, ty, 1.f);
            TK_CHECK(std::fabs(c->param(pEchoTime) * (kNumEchoTimes - 1) - (float)k) < 1e-3f, "echo time, notch %d: %.3f", k, c->param(pEchoTime));
        }
        e->simulateWheel(tx, ty, -2.f);
        TK_CHECK(std::fabs(c->param(pEchoTime) * (kNumEchoTimes - 1) - (float)(kNumEchoTimes - 3)) < 1e-3f, "echo time, two notches down: %.3f", c->param(pEchoTime));
        e->simulateRightClick(tx, ty);
        TK_CHECK(c->param(pEchoTime) == 0.0f, "right-click on ECHO TIME: %.3f", c->param(pEchoTime));
        e->undo();
        TK_CHECK(c->param(pEchoTime) > 0.5f, "undo of the right-click on ECHO TIME");
        e->simulateRightClick(tx, ty);
        e->simulateWheel(47, 229, -1.f);
        TK_CHECK(c->param(pEra) == 1.0f, "ERA: wheel down at the lower row");
        e->simulateWheel(47, 229, 1.f);
        TK_CHECK(c->param(pEra) == 0.0f, "ERA: wheel up does not go to CLASSIC");
        e->simulateRightClick(47, 229);
        TK_CHECK(c->param(pEra) == 1.0f, "right-click on ERA does not give the default");
        TK_CHECK(host.open == 0 && host.bad == 0 && host.edits > before, "gestures are not balanced");
        // the display and the fossil change the view only
        std::vector<float> was;
        for (int i = 0; i < c->numParams(); ++i) was.push_back(c->param(i));
        const int edits = host.edits;
        const auto picture = [&] { return std::vector<uint32_t>(e->renderFrame()); };
        const int spots[2][2] = {{100, 66}, {157, 260}};
        for (const auto& at : spots) {
            const int x = at[0], y = at[1];
            const auto a = picture();
            click(x, y);
            const auto b = picture();
            size_t diff = 0;
            for (size_t i = 0; i < a.size(); ++i) diff += a[i] != b[i];
            TK_CHECK(diff > 2000, "click at %d,%d changed %d pixels", x, y, (int)diff);
            click(x, y);
        }
        for (int i = 0; i < c->numParams(); ++i) TK_CHECK(c->param(i) == was[(size_t)i], "a click on the display changed param %d", i);
        TK_CHECK(host.edits == edits, "a click on the display sent edits");
        // every parameter has a control: 13 knobs, and ERA, ECHO TIME and PATCH above
        for (int i = 0; i < c->numParams(); ++i) {
            int n = 0;
            for (const auto& k : e->knobs()) n += k.param == i;
            TK_CHECK(n == (i == pPatch || i == pEra || i == pEchoTime ? 0 : 1), "param %d has %d knobs", i, n);
        }
        for (int i = 0; i < kNumPatches; ++i) TK_CHECK(c->programCategory(i) && c->programCategory(i)[0], "patch %d has no category", i);
        e.reset();
        c->host = nullptr;
    }

    // all patches in both eras: no allocation while painting, and the same frames give the same picture
    if (tk::section("editor.paint")) {
        long long allocs = 0;
        uint32_t sum[2] = {0, 0};
        for (int pass = 0; pass < 2; ++pass) {
            std::unique_ptr<PluginCore> c(createPluginCore());
            c->prepare(sr, 800);
            std::unique_ptr<gui::Editor> e(c->createEditor());
            e->simulateTicks(1); e->renderFrame();
            double ppq = 0;
            std::vector<float> l(1600), r(1600);
            for (int i = 0; i < kNumPatches; ++i) {
                setPatch(c.get(), i, i % 2 == 0);
                c->setParam(pVolume, 1.0f);
                c->setParam(pEcho, 0.8f);
                for (int f = 0; f < 24; ++f) {
                    Transport t;
                    t.valid = t.playing = true; t.ppq = ppq;
                    c->setTransport(t);
                    const int note = patch(i).cat[0] == 'D' ? 28 : 48;
                    const MidiEvent on[3] = {tk::noteOn(0, note, 120), tk::noteOn(0, note + 7, 120), tk::noteOn(0, note + 12, 120)};
                    const MidiEvent off[3] = {tk::noteOff(0, note), tk::noteOff(0, note + 7), tk::noteOff(0, note + 12)};
                    c->setMidi(f == 2 ? on : f == 18 ? off : nullptr, f == 2 || f == 18 ? 3 : 0);
                    const float* in[2] = {l.data(), r.data()};
                    float* out[2] = {l.data(), r.data()};
                    c->process(in, out, 1600);
                    ppq += 1600.0 / sr * 2.0;
                    e->simulateTicks(1);
                    tk::AllocGuard guard;
                    const auto& px = e->renderFrame();
                    allocs += guard.count();
                    if (f % 6 == 5) for (uint32_t v : px) sum[pass] = (sum[pass] ^ v) * 16777619u;
                }
            }
        }
        TK_CHECK(allocs == 0, "%lld allocations while painting", allocs);
        TK_CHECK(sum[0] == sum[1], "two editors with the same input paint different pictures");
    }

    // what the display reads
    if (tk::section("editor.taps")) {
        std::unique_ptr<PluginCore> c(createPluginCore());
        for (double fs : {44100.0, 96000.0}) {
            c->prepare(fs, 512);
            TK_CHECK(std::fabs(epochEngine(c.get())->scopeRate.load() - fs * 0.5) < 1.0, "scope rate at %.0f", fs);
        }
        c->prepare(sr, 512);
        setPatch(c.get(), patchByName("Rise Up"));
        c->setParam(pEchoTime, 5.0f / (kNumEchoTimes - 1));   // 1/4
        render(c.get(), chordEvents({48}, 0.0, 6.0), 4.0);    // half of four bars at 120 bpm
        Engine* eng = epochEngine(c.get());
        TK_CHECK(std::fabs(eng->echoShownSec.load() - 0.5f) < 0.01f, "echo time %.3f s", eng->echoShownSec.load());
        TK_CHECK(std::fabs(eng->riserShown.load() - 0.5f) < 0.02f && std::fabs(eng->riserBarsShown.load() - 4.0f) < 0.01f, "riser at %.3f of %.2f bars",
                 eng->riserShown.load(), eng->riserBarsShown.load());
    }
}
