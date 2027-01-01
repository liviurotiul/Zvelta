// Tests for what version 1.1 added: old sessions, ERA, AIR, WIDTH, DUCK, ECHO TIME, the wider knob ranges, the new
// patches (included by epoch_test.cpp after its helpers).

// Level (RMS, dBFS) and four bands relative to it (20-120, 120-500, 500-2k, 2-8 kHz) of the 52 patches as version 1.0
// played them: the chord of levelChord() at velocity 100, power average of four passes (1.0 drew random phases).
struct Ref10 { float level, band[4]; };
const Ref10 kRef10[kNumOldPatches] = {
#include "epoch_ref10.inc"
};

Ref10 measure10(PluginCore* c, int i, int passes) {
    const auto chord = levelChord(i);
    const double hold = patch(i).riser != Riser::None ? 3.5 : 2.0;
    double lv = 0, b[4] = {0, 0, 0, 0};
    const double f[5] = {20, 120, 500, 2000, 8000};
    for (int k = 0; k < passes; ++k) {
        render(c, {tk::cc(0, 120, 0)}, 0.7);
        auto s = render(c, chordEvents(chord, 0.0, hold), hold);
        lv += std::pow(10.0, rmsDb2(s, 0, s.L.size()) / 10.0) / passes;
        const double all = std::pow(10.0, bandDb(s, 20, 20000, 0, s.L.size()) / 10.0);
        for (int q = 0; q < 4; ++q) b[q] += std::pow(10.0, bandDb(s, f[q], f[q + 1], 0, s.L.size()) / 10.0) / all / passes;
    }
    Ref10 r;
    r.level = (float)(10.0 * std::log10(lv + 1e-20));
    for (int q = 0; q < 4; ++q) r.band[q] = (float)(10.0 * std::log10(b[q] + 1e-12));
    return r;
}

#ifndef EPOCH_10
// the state chunk of version 1.0: header, 11 values
std::vector<uint8_t> state10(PluginCore* c, int prog, const float* v) {
    std::vector<uint8_t> s = c->saveState();
    s.resize(16 + 4 * 11);
    const uint32_t n = 11, p = (uint32_t)prog;
    std::memcpy(s.data() + 8, &n, 4);
    std::memcpy(s.data() + 12, &p, 4);
    std::memcpy(s.data() + 16, v, 4 * 11);
    return s;
}

void newChecks(PluginCore* c, Engine* eng) {
    using tk::cc; using tk::noteOn; using tk::noteOff;
    auto S = [](double t) { return (int)at(t); };

    if (tk::section("session10")) {   // what a project of version 1.0 stores must find the same patch and ERA = CLASSIC
        static const char* const kOrder[kNumOldPatches] = {
            "Horizon", "Velvet", "Neon Rain", "Cathedral", "Black Sun", "Requiem", "Ash Choir", "Seraph", "Dark Monks", "Ice Strings", "Crescendo",
            "Tremolo", "Flautando", "Spiccato", "Shriek", "Braam", "Braam Stab", "Braam Rise", "Leviathan", "Iron Cluster", "Titan Brass",
            "Impact Boom", "Anvil", "Sub Drop", "Whoosh", "Rise Up", "Endless Rise", "Endless Fall", "Downfall", "Fury Swell", "Abyss", "Throat",
            "Dread", "Reactor", "Bowed Metal", "Glass Veil", "Dust Cloud", "Old Tape", "Wind", "Hybrid Pulse", "Gallop", "Heartbeat", "Grid Arp",
            "Night Arp", "Felt Ghost", "Clockwork", "Music Box", "Harp Pluck", "Sub Pressure", "Octave Bass", "Neon Bass", "Future Lead"};
        for (int i = 0; i < kNumOldPatches; ++i) {
            const Patch& p = patch(i, false);
            TK_CHECK(!std::strcmp(p.name, kOrder[i]), "patch %d is %s, was %s", i, p.name, kOrder[i]);
            const float pv = (float)i / 51.0f;     // as 1.0 stored it
            const float v[11] = {0.31f, 0.5f, 0.62f, 0.5f, p.kDrv, p.kSub, p.kShm, p.kEch, 0.44f, 0.7f, pv};
            c->loadProgram(60);
            c->setParam(pAir, 0.9f); c->setParam(pDuck, 0.9f); c->setParam(pWidth, 0.1f); c->setParam(pEchoTime, 1.0f);
            const auto st = state10(c, i, v);
            TK_CHECK(c->loadState(st.data(), st.size()), "a 1.0 state does not load");
            bool same = true;
            for (int k = 0; k < 11; ++k) same = same && std::fabs(c->param(k) - v[k]) < 1e-6f;
            c->reset();
            render(c, {}, 0.02);
            TK_CHECK(same && c->currentProgram() == i && eng->currentPatch() == i && !eng->currentModern(), "1.0 session with %s opens as %s%s", kOrder[i],
                     patch(eng->currentPatch()).name, eng->currentModern() ? " (MODERN)" : "");
            TK_CHECK(c->param(pEra) == 0.0f && c->param(pAir) == 0.0f && c->param(pDuck) == 0.0f && c->param(pEchoTime) == 0.0f && c->param(pWidth) == 0.5f,
                     "%s: a 1.0 session gets other new knobs than off / middle", kOrder[i]);
            TK_CHECK(patchFromParam(pv) == i, "automation of Patch at %.4f selects %s", pv, patch(patchFromParam(pv)).name);
        }
        for (int i = 0; i < kNumPatches; ++i) TK_CHECK(patchFromParam(patchToParam(i)) == i, "Patch value of %s", patch(i).name);
        // a drawn or ramped automation curve of PATCH: 1.0 rounded every value to the nearest of its 52 patches
        int other = 0;
        const int n = 20000;
        for (int k = 0; k <= n; ++k) {
            const float v = (float)k / (float)n;
            c->setParam(pPatch, v);
            const int got = c->currentProgram();      // (right at the border between two patches either one is fine)
            other += got != (int)((v - 0.0006f) * 51.0f + 0.5f) && got != (int)((v + 0.0006f) * 51.0f + 0.5f);
        }
        std::printf("PATCH swept from 0 to 1: %.2f %% of the values select another patch than in 1.0\n", 100.0 * other / n);
        TK_CHECK(other < n * 0.02, "%.1f %% of a PATCH sweep selects another patch than in 1.0", 100.0 * other / n);
        for (float v : {0.05f, 0.15f, 0.2f}) {
            c->setParam(pPatch, v);
            TK_CHECK(c->currentProgram() == (int)(v * 51.0f + 0.5f), "PATCH at %.2f is %s", v, c->programName(c->currentProgram()));
        }
        // browsing in an old session stays in CLASSIC, and a new instance starts in MODERN
        c->setParam(pEra, 0.0f);
        c->loadProgram(20); c->loadProgram(21); c->loadProgram(20);
        render(c, {}, 0.05);
        TK_CHECK(c->param(pEra) == 0.0f && !eng->currentModern(), "choosing a patch switches ERA");
        std::unique_ptr<PluginCore> fresh(createPluginCore());
        TK_CHECK(fresh->param(pEra) == 1.0f, "a new instance does not start in MODERN");
    }
    if (tk::section("session10.sound", kNumOldPatches)) {   // ... and sound as it did
        double wl = 0, wb = 0;
        for (int i = 0; i < kNumOldPatches; ++i) {
            if (!tk::mine(i)) continue;
            setPatch(c, i, false);
            const Ref10 r = measure10(c, i, patch(i).strike() ? 1 : 4), &w = kRef10[i];
            const double dl = r.level - w.level;
            double db = 0;
            for (int q = 0; q < 4; ++q) if (w.band[q] > -30.0f) { const double d = r.band[q] - w.band[q]; if (std::fabs(d) > std::fabs(db)) db = d; }
            std::printf("  1.0 -> CLASSIC %-12s level %+.1f dB, bands at most %+.1f dB\n", patch(i).name, dl, db);
            // a strike has one fixed start phase now, 1.0 drew it: its single hits lay up to 4 dB (lows: 15 dB) apart
            const bool st = patch(i).strike();
            TK_CHECK(std::fabs(dl) < (st ? 2.5 : 1.5) && std::fabs(db) < (st ? 5.0 : 3.0), "%s in an old session: level %+.1f dB, a band %+.1f dB", patch(i).name, dl, db);
            wl = std::max(wl, std::fabs(dl)); wb = std::max(wb, std::fabs(db));
        }
        std::printf("old sessions: level within %.1f dB, bands within %.1f dB of version 1.0\n", wl, wb);
    }
    if (tk::section("era")) {
        // switched under a held chord: a fade like a patch change, no click, the knobs stay
        setPatch(c, patchByName("Ice Strings"));
        const float tone = 0.4f;
        c->setParam(pTone, tone);
        auto s = renderAuto(c, chordEvents({48, 55, 60}, 0.0, 5.0), 4.0, {{2.0, pEra, 0.0f}, {3.0, pEra, 1.0f}});
        const double r0 = hpResidualDb(s.L, 12000, at(1.0), at(1.95)), r1 = hpResidualDb(s.L, 12000, at(1.99), at(2.1)), r2 = hpResidualDb(s.L, 12000, at(2.99), at(3.1));
        std::printf("ERA under a held chord: HP residual %.1f / %.1f dBFS (before %.1f), level %.1f / %.1f / %.1f dB\n", r1, r2, r0, rmsAt(s, 1.5, 1.9),
                    rmsAt(s, 2.5, 2.9), rmsAt(s, 3.6, 3.9));
        TK_CHECK(r1 < r0 + 6.0 && r2 < r0 + 6.0, "ERA clicks");
        TK_CHECK(c->param(pTone) == tone && eng->currentModern(), "ERA moved a knob");
    }
    if (tk::section("air", kNumPatches)) {
        double least = 100;
        for (int i = 0; i < kNumPatches; ++i) {
            if (!tk::mine(i)) continue;
            double hi[2], lo[2];
            for (int e = 0; e < 2; ++e) {
                setPatch(c, i);
                render(c, {}, 0.05); c->reset();      // both takes start from the same state: same phases, same grains
                c->setParam(pAir, (float)e);
                const double hold = patch(i).riser != Riser::None ? 3.5 : patch(i).cloud > 0.0f || patch(i).arp ? 8.0 : 1.5;   // random grains and notes: longer
                auto s = render(c, chordEvents(levelChord(i), 0.0, hold), hold);
                hi[e] = bandDb(s, 7000, 16000, 0, s.L.size()); lo[e] = bandDb(s, 40, 500, 0, s.L.size());
            }
            const double d = hi[1] - hi[0];
            least = std::min(least, d);
            std::printf("  AIR %-12s %+5.1f dB at 7-16 kHz (%.0f dB under the lows without, %.2f), lows %+.1f dB\n", patch(i).name, d, lo[0] - hi[0], lo[0], lo[1] - lo[0]);
            TK_CHECK(d > 4.0 && std::fabs(lo[1] - lo[0]) < 1.0, "%s: AIR 0 -> 1 gives %+.1f dB at 7-16 kHz, %+.1f dB in the lows", patch(i).name, d, lo[1] - lo[0]);
        }
        std::printf("AIR 0 -> 1: at least %+.1f dB at 7-16 kHz\n", least);
    }
    if (tk::section("width")) {
        for (const char* nm : {"Horizon", "Braam", "Doom Organ", "Titan Brass", "White Riser"}) {
            double w[3], mono[3], corr = 1;
            for (int e = 0; e < 3; ++e) {
                setPatch(c, patchByName(nm));
                c->setParam(pWidth, 0.5f * (float)e);
                auto s = render(c, chordEvents({40, 47, 52}, 0.0, 3.0), 3.0);
                w[e] = widthAt(s, 0.5, 3.0);
                std::vector<float> m(s.L.size());
                for (size_t k = 0; k < m.size(); ++k) m[k] = 0.5f * (s.L[k] + s.R[k]);
                mono[e] = tk::rmsDb(m, at(0.5), at(3.0));
                if (e == 2) corr = lowCorr(s, 120.0);
            }
            std::printf("WIDTH %-11s: side %.1f / %.1f / %.1f dB, mono sum %+.1f / %+.1f dB, below 120 Hz correlation %.3f\n", nm, w[0], w[1], w[2], mono[0] - mono[1],
                        mono[2] - mono[1], corr);
            TK_CHECK(w[0] < -50.0 && w[2] > w[1] + 2.0, "%s: WIDTH 0 / 1 gives %.1f / %.1f dB of side (%.1f in the middle)", nm, w[0], w[2], w[1]);
            TK_CHECK(std::fabs(mono[0] - mono[1]) < 1.0 && std::fabs(mono[2] - mono[1]) < 1.5, "%s: WIDTH changes the mono sum", nm);
            if (std::strcmp(nm, "White Riser")) TK_CHECK(corr > 0.9, "%s: WIDTH opens the bass (%.2f)", nm, corr);
        }
    }
    if (tk::section("duck")) {
        for (const char* nm : {"Clockwork", "Titan Brass"}) {
            double play[2], gap[2];
            for (int e = 0; e < 2; ++e) {
                setPatch(c, patchByName(nm));
                c->setParam(pSpace, 1.0f); c->setParam(pShimmer, 0.0f); c->setParam(pRelease, 0.2f);
                c->setParam(pDuck, (float)e);
                std::vector<MidiEvent> ev;
                for (int k = 0; k < 16; ++k) { ev.push_back(noteOn(S(0.125 * k), 60 + 3 * (k % 4))); ev.push_back(noteOff(S(0.125 * k + 0.1), 60 + 3 * (k % 4))); }
                auto s = render(c, ev, 4.0);
                play[e] = widthAt(s, 1.0, 2.0);        // the reverb is the wide part of these sounds
                gap[e] = rmsAt(s, 2.8, 3.6);
            }
            std::printf("DUCK %-11s: side while playing %+.1f dB, tail in the gap %+.1f dB\n", nm, play[1] - play[0], gap[1] - gap[0]);
            TK_CHECK(play[1] < play[0] - 2.5 && std::fabs(gap[1] - gap[0]) < 2.0, "%s: DUCK does not clear the notes or eats the tail (%+.1f / %+.1f dB)", nm,
                     play[1] - play[0], gap[1] - gap[0]);
        }
    }
    if (tk::section("echotime")) {   // the first repeat of a short click of a note, for every note value at two tempos
        for (double bpm : {120.0, 87.0})
            for (int k = 0; k < kNumEchoTimes; ++k) {
                setPatch(c, patchByName("Clockwork"));
                c->setParam(pSpace, 0.0f); c->setParam(pShimmer, 0.0f); c->setParam(pEcho, 0.8f); c->setParam(pRelease, 0.0f);
                c->setParam(pEchoTime, (float)k / (float)(kNumEchoTimes - 1));
                const double beats = k == 0 ? patch(patchByName("Clockwork")).echoBeats : echoTime(k).beats, want = beats * 60.0 / bpm;
                auto s = render(c, chordEvents({84}, 0.0, 0.02), want + 0.3, bpm);
                double tp = 0;
                peak10(s, std::max(0.09, want - 0.06), want + 0.06, &tp);
                char t[32];
                c->hostText(pEchoTime, (float)k / (float)(kNumEchoTimes - 1), t, sizeof t);
                TK_CHECK(std::fabs(tp - want) < 0.012, "ECHO TIME %s at %.0f bpm: repeat at %.3f s, want %.3f", t, bpm, tp, want);
            }
    }
    if (tk::section("echo.level", kNumPatches)) {   // ECHO at the patch's own setting is heard (1.0: 19 patches with the echo on hid it)
        for (int i = 0; i < kNumPatches; ++i) {
            if (!tk::mine(i) || patch(i).kEch < 0.02f) continue;
            St s[2];
            for (int e = 0; e < 2; ++e) {
                setPatch(c, i);
                c->setParam(pSpace, 0.0f); c->setParam(pShimmer, 0.0f); c->setParam(pMotion, 0.0f);
                if (!e) c->setParam(pEcho, 0.0f);
                s[e] = render(c, chordEvents(levelChord(i), 0.0, 1.0), 4.0);
            }
            double note = -200, rep = -200;      // the loudest 200 ms of the notes and of what the echo adds after them
            for (double t = 0.0; t < 0.85; t += 0.1) note = std::max(note, bandDb(s[0], 20, 20000, at(t), at(t + 0.2)));
            for (double t = 1.0; t < 3.75; t += 0.1) {
                const double w = bandDb(s[1], 20, 20000, at(t), at(t + 0.2)), d = bandDb(s[0], 20, 20000, at(t), at(t + 0.2));
                if (w > d + 1.0) rep = std::max(rep, w);
            }
            const double wet = rep - note;
            std::printf("  echo of %-12s %.1f dB under the notes\n", patch(i).name, -wet);
            TK_CHECK(wet > -24.0, "%s: the echo is %.1f dB under the notes", patch(i).name, -wet);
        }
    }
    if (tk::section("ranges")) {
        // ATTACK below the middle on a struck patch: MODERN sharpens the strike, CLASSIC cannot be shorter than the patch
        double a[2];
        for (int e = 0; e < 2; ++e) {
            setPatch(c, patchByName("Impact Boom"));
            c->setParam(pAttack, e ? 0.0f : 0.5f); c->setParam(pSpace, 0.0f);
            auto s = render(c, chordEvents({31}, 0.0, 1.0), 1.0);
            a[e] = rmsAt(s, 0.0, 0.012) - rmsAt(s, 0.05, 0.3);
        }
        std::printf("ATTACK 0.5 -> 0 on Impact Boom: first 12 ms %+.1f dB against the body\n", a[1] - a[0]);
        TK_CHECK(a[1] - a[0] > 3.0, "ATTACK below the middle does nothing on a hit (%+.1f dB)", a[1] - a[0]);
        // DRIVE changes the tone, not the level, also where the voices themselves are driven (up to 6.4 dB before)
        for (const char* nm : {"Downtune Hit", "Djent Pulse", "Throat", "Dread", "Riff Layer", "Hybrid Braam"}) {
            double v[2];
            for (int e = 0; e < 2; ++e) {
                const int i = patchByName(nm);
                setPatch(c, i);
                c->setParam(pDrive, (float)e);
                const Phrase ph = playPhrase(i);
                v[e] = kMomentaryMax(render(c, ph.ev, ph.sec, ph.bpm, 128));
            }
            std::printf("DRIVE 0 -> 1 on %-12s %+.1f dB\n", nm, v[1] - v[0]);
            TK_CHECK(std::fabs(v[1] - v[0]) < 3.0, "%s: DRIVE 0 -> 1 changes the level by %+.1f dB", nm, v[1] - v[0]);
        }
        // MOTION above the middle: more movement on a patch with a small LFO
        double m[2];
        for (int e = 0; e < 2; ++e) {
            setPatch(c, patchByName("Ice Strings"));
            c->setParam(pMotion, e ? 1.0f : 0.5f); c->setParam(pSpace, 0.0f);
            auto s = render(c, chordEvents({48}, 0.0, 14.0), 14.0);
            double sum = 0, sq = 0;
            int n = 0;
            for (double t = 2.0; t < 13.5; t += 0.5) { const double v = bandDb(s, 2500, 9000, at(t), at(t + 0.5)) - bandDb(s, 100, 600, at(t), at(t + 0.5)); sum += v; sq += v * v; ++n; }
            m[e] = std::sqrt(std::max(0.0, sq / n - sum * sum / n / n));
        }
        std::printf("MOTION 0.5 -> 1 on Ice Strings: brightness moves %.2f -> %.2f dB\n", m[0], m[1]);
        TK_CHECK(m[1] > 1.6 * m[0], "MOTION above the middle adds no movement (%.2f -> %.2f dB)", m[0], m[1]);
        // TONE on the two patches whose filter sits far above the sound
        for (const char* nm : {"Cathedral", "Endless Fall"}) {
            double b[2];
            for (int e = 0; e < 2; ++e) {
                setPatch(c, patchByName(nm));
                c->setParam(pTone, (float)e);
                auto s = render(c, chordEvents({48, 55}, 0.0, 4.0), 4.0);
                b[e] = bandDb(s, 1000, 6000, at(2.0), at(4.0)) - bandDb(s, 60, 400, at(2.0), at(4.0));
            }
            std::printf("TONE 0 -> 1 on %s: 1-6 kHz %+.1f dB against the lows\n", nm, b[1] - b[0]);
            TK_CHECK(b[1] - b[0] > 6.0, "TONE barely moves %s (%+.1f dB)", nm, b[1] - b[0]);
        }
    }
    // TONE on patches without a filter: Sub Drop is two sines and a click, so TONE sets the octave partial and the click
    if (tk::section("tone.nofilter")) {
        for (const char* nm : {"Sub Drop", "Impact Boom"}) {
            double b[2];
            for (int e = 0; e < 2; ++e) {
                setPatch(c, patchByName(nm));
                c->setParam(pTone, (float)e); c->setParam(pDrive, 0.0f); c->setParam(pSub, 0.0f);
                auto s = render(c, chordEvents({33}, 0.0, 1.0), 1.0);
                // (the pitch of Impact Boom falls from two octaves above the key)
                b[e] = bandDb(s, std::strcmp(nm, "Sub Drop") ? 800 : 85, 4000, 0, at(0.4)) - bandDb(s, 25, 70, 0, at(0.4));
            }
            char lo[32], hi[32];
            c->formatParam(pTone, 0.0f, lo, sizeof lo); c->formatParam(pTone, 1.0f, hi, sizeof hi);
            std::printf("TONE 0 -> 1 on %s (%s .. %s): the top %+.1f dB against the fundamental\n", nm, lo, hi, b[1] - b[0]);
            TK_CHECK(b[1] - b[0] > (std::strcmp(nm, "Sub Drop") ? 3.0 : 6.0), "TONE barely moves %s (%+.1f dB)", nm, b[1] - b[0]);
            TK_CHECK(std::strstr(lo, "dB") && std::strstr(hi, "dB"), "%s has no filter, but TONE shows octaves (%s)", nm, hi);
        }
    }
    if (tk::section("controllers")) {   // CC11 expression and CC2 breath (ERA = MODERN)
        for (bool modern : {true, false}) {
            double v[3];
            for (int e = 0; e < 3; ++e) {
                setPatch(c, patchByName("Ice Strings"), modern);
                c->setParam(pSpace, 0.0f);
                std::vector<MidiEvent> ev = chordEvents({60}, 0.0, 3.0);
                if (e == 1) ev.push_back(cc(0, 11, 0));                                            // a host that sends 0 at the start
                if (e == 2) { ev.push_back(cc(0, 11, 127)); ev.push_back(cc(S(1.0), 11, 32)); }
                auto s = render(c, ev, 2.5);
                v[e] = rmsAt(s, 1.5, 2.4);
            }
            std::printf("CC11 (%s): 0 at the start %+.1f dB, 127 then 32 %+.1f dB\n", modern ? "MODERN" : "CLASSIC", v[1] - v[0], v[2] - v[0]);
            TK_CHECK(std::fabs(v[1] - v[0]) < 1.0, "CC11 = 0 at the start silences the synth");
            TK_CHECK(modern ? (v[2] - v[0] < -15.0) : (std::fabs(v[2] - v[0]) < 1.0), "CC11 32: %+.1f dB", v[2] - v[0]);
        }
        double b[2];
        for (int e = 0; e < 2; ++e) {
            setPatch(c, patchByName("Abyss"));
            auto ev = chordEvents({40}, 0.0, 4.0);
            ev.push_back(cc(0, 2, e ? 127 : 0));
            auto s = render(c, ev, 4.0);
            b[e] = bandDb(s, 500, 4000, at(2.0), at(4.0));
        }
        TK_CHECK(b[1] > b[0] + 6.0, "CC2 does not work as the mod wheel (%+.1f dB)", b[1] - b[0]);
    }
    if (tk::section("timing")) {   // bars follow the time signature, risers land on a beat, triplets count twelve steps
        auto run = [&](const char* nm, int num, int den, double ppq0, double sec, bool modern) {
            setPatch(c, patchByName(nm), modern);
            const int blk = 128;
            std::vector<float> z(blk, 0.f), l(blk), r(blk);
            double tEnd = -1;
            for (int p = 0; p < (int)(sec * sr); p += blk) {
                Transport t;
                t.bpm = 120; t.valid = true; t.playing = true; t.tsNum = num; t.tsDen = den; t.ppq = ppq0 + (double)p / sr * 2.0;
                c->setTransport(t);
                const MidiEvent on = noteOn(0, 48);
                c->setMidi(&on, p == 0 ? 1 : 0);
                const float* in[2] = {z.data(), z.data()};
                float* out[2] = {l.data(), r.data()};
                c->process(in, out, blk);
                if (tEnd < 0 && eng->riserShown.load() >= 0.9995f) tEnd = (double)p / sr;
            }
            c->setMidi(nullptr, 0);
            return tEnd;
        };
        const double f44 = run("Braam Rise", 4, 4, 0.0, 6.0, true), f34 = run("Braam Rise", 3, 4, 0.0, 6.0, true), c34 = run("Braam Rise", 3, 4, 0.0, 6.0, false);
        const double late = run("Braam Rise", 4, 4, 0.1, 6.0, true);
        std::printf("2-bar riser at 120 bpm ends at %.2f s in 4/4, %.2f s in 3/4 (CLASSIC %.2f); played 50 ms late: %.2f s\n", f44, f34, c34, late);
        TK_CHECK(std::fabs(f44 - 4.0) < 0.03 && std::fabs(f34 - 3.0) < 0.03 && std::fabs(c34 - 4.0) < 0.03, "riser length does not follow the time signature");
        TK_CHECK(std::fabs(late - 3.95) < 0.03, "a riser played 50 ms late peaks at %.2f s, not on the beat at 3.95", late);
        setPatch(c, patchByName("Triplet Run"));
        eng->gateTrigCount = 0;
        render(c, chordEvents({48}, 0.0, 2.0), 2.01, 120.0);
        TK_CHECK(eng->gateTrigCount >= 24 && std::abs(eng->gateTrigLog[6] - eng->gateTrigLog[0] - S(0.5)) <= 1, "Triplet Run: %d steps in two seconds", eng->gateTrigCount);
    }
    if (tk::section("distinct", 1)) {   // no new patch is a copy of another one
        std::vector<Features> f;
        for (int i = 0; i < kNumPatches; ++i) {
            setPatch(c, i);
            const double hold = patch(i).riser != Riser::None ? 3.5 : 2.0;
            f.push_back(features(render(c, chordEvents({40, 47, 52}, 0.0, hold), hold + 1.5)));
        }
        for (int i = kNumOldPatches; i < kNumPatches; ++i) {
            double best = 1e9;
            int who = 0;
            for (int j = 0; j < kNumPatches; ++j) if (j != i) { const double d = featureDist(f[i], f[j]); if (d < best) { best = d; who = j; } }
            std::printf("  %-12s nearest: %-12s %.1f dB\n", patch(i).name, patch(who).name, best);
            TK_CHECK(best > 3.0, "%s sounds like %s (%.1f dB)", patch(i).name, patch(who).name, best);
        }
    }
}
#endif
