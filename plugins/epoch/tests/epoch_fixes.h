// Regression tests, one per bug fixed in version 1.1 (included by epoch_test.cpp after its helpers). Each ran against
// version 1.0 as well and failed there; the number it gave is in the comment.

// the highest point of the wave between the samples (8 steps per sample, 48-tap windowed sinc, only where it can matter)
double truePeakDb(const St& s) {
    constexpr int kHalf = 24, kSteps = 8;
    double w[kSteps][2 * kHalf];
    for (int q = 0; q < kSteps; ++q)
        for (int i = 0; i < 2 * kHalf; ++i) {
            const double x = (double)(i - kHalf + 1) - (double)q / kSteps, pi = 3.14159265358979;
            w[q][i] = (std::fabs(x) < 1e-9 ? 1.0 : std::sin(pi * x) / (pi * x)) * (0.5 + 0.5 * std::cos(pi * x / (kHalf + 1)));
        }
    double most = 0;
    for (const auto* v : {&s.L, &s.R})
        for (size_t i = kHalf; i + kHalf + 1 < v->size(); ++i) {
            const float* x = v->data() + i;
            most = std::max(most, (double)std::fabs(x[0]));
            if (std::max(std::fabs(x[0]), std::fabs(x[1])) < 0.5f) continue;
            for (int q = 1; q < kSteps; ++q) {
                double y = 0;
                for (int k = 0; k < 2 * kHalf; ++k) y += w[q][k] * x[k - kHalf + 1];
                most = std::max(most, std::fabs(y));
            }
        }
    return 20.0 * std::log10(most + 1e-12);
}

void fixChecks(PluginCore* c, Engine* eng) {
    using tk::cc; using tk::noteOn; using tk::noteOff;
    auto S = [](double t) { return (int)at(t); };

    // change to an arp patch with the pedal down: the voice allocator held every step of the arp as well
    if (tk::section("fix.pedal-arp")) {
        setPatch(c, patchByName("Horizon"));
        render(c, {cc(0, 64, 127)}, 0.1);
        c->setParam(pPatch, patchToParam(patchByName("Grid Arp")));
        render(c, {noteOn(S(0.1), 48), noteOn(S(0.1), 55)}, 0.5);
        int most = 0;
        for (int k = 0; k < 20; ++k) { render(c, {}, 0.1); most = std::max(most, eng->voicesActive.load()); }
        render(c, {noteOff(0, 48), noteOff(0, 55), cc(100, 64, 0)}, 1.5);
        const int left = eng->voicesActive.load();
        std::printf("pedal down, then an arp patch: at most %d voices, %d left 1.5 s after pedal-up\n", most, left);
        TK_CHECK(most <= 4 && left == 0, "pedal + arp: %d voices at once, %d stuck", most, left);
    }
    // the bass mono-maker turned the side signal round near 160 Hz: a voice on the left had its 150-250 Hz on the right
    if (tk::section("fix.mono-phase")) {
        setPatch(c, patchByName("Ice Strings"));
        c->setParam(pMotion, 0.0f);
        eng->soloOscA = false; eng->fxBypass = true;
        int wrong = 0, seen = 0;
        for (int k = 0; k < 6; ++k) {
            auto s = render(c, chordEvents({31}, 0.0, 1.0), 2.8);
            auto lr = [&](double f0, double f1) {
                St l, r;
                l.L = l.R = s.L; r.L = r.R = s.R;
                return bandDb(l, f0, f1, at(0.3), at(1.0)) - bandDb(r, f0, f1, at(0.3), at(1.0));
            };
            const double lo = lr(180, 260), hi = lr(600, 2000);
            if (std::fabs(hi) < 0.7) continue;
            ++seen;
            if (lo * hi < 0.0) ++wrong;
            std::printf("mono-maker: L-R %+.1f dB at 180-260 Hz, %+.1f dB at 600-2k\n", lo, hi);
        }
        eng->fxBypass = false;
        TK_CHECK(seen >= 2 && wrong == 0, "the low mids sit on the other side than the highs (%d of %d voices)", wrong, seen);
    }
    // SPACE and ECHO from 0 under a held chord: the effect woke up with a step of its input
    if (tk::section("fix.fx-on")) {
        for (int k : {(int)pSpace, (int)pEcho}) {
            setPatch(c, patchByName("Abyss"));
            c->setParam(pSpace, 0.0f); c->setParam(pEcho, 0.0f); c->setParam(pDrive, 0.0f);
            const auto ev = chordEvents({40, 47}, 0.0, 6.0);
            auto s = renderAuto(c, ev, 5.0, {{3.0, k, 0.6f}});
            const double before = hpResidualDb(s.L, 3000, at(2.5), at(2.99)), on = hpResidualDb(s.L, 3000, at(2.99), at(4.9));
            std::printf("%s from 0 under a held chord: HP residual %.1f dBFS (before %.1f)\n", c->info(k).name, on, before);
            TK_CHECK(on < -68.0, "%s switched on under a held chord clicks (%.1f dBFS)", c->info(k).name, on);
        }
    }
    // played live, the first key of an arp waited for the next step of the grid (up to a whole step late)
    if (tk::section("fix.arp-late")) {
        setPatch(c, patchByName("Night Arp"));
        c->setParam(pSpace, 0.0f); c->setParam(pEcho, 0.0f);
        auto s = render(c, chordEvents({60}, 0.53, 2.0), 1.2);          // 30 ms after a step (1/8 at 120 = 0.25 s)
        size_t on = 0;
        while (on < s.L.size() && std::fabs(s.L[on]) < 1e-3f) ++on;
        const double ms = 1000.0 * ((double)on / sr - 0.53);
        std::printf("arp key 30 ms after the step: sounds %.1f ms later\n", ms);
        TK_CHECK(ms < 15.0, "a late arp key sounds %.0f ms later", ms);                                   // 1.0: 221 ms
        // and a key just before the grid still waits for it
        setPatch(c, patchByName("Night Arp"));
        c->setParam(pSpace, 0.0f); c->setParam(pEcho, 0.0f);
        s = render(c, chordEvents({60}, 0.70, 2.0), 1.2);
        on = 0;
        while (on < s.L.size() && std::fabs(s.L[on]) < 1e-3f) ++on;
        TK_CHECK(std::fabs((double)on / sr - 0.75) < 0.01, "a key 50 ms early sounds at %.3f s, not on the step", (double)on / sr);
    }
    // the same key again while it still sounds: swell and riser patches cut the old voice dead
    if (tk::section("fix.retrigger")) {
        for (const char* nm : {"Fury Swell", "Whoosh", "Rise Up", "Sub Drop"}) {
            setPatch(c, patchByName(nm));
            eng->fxBypass = true;
            const double T = patch(patchByName(nm)).riserBars * 1.9;
            const double t2 = patch(patchByName(nm)).riser == Riser::None || patch(patchByName(nm)).riser == Riser::Fall ? 0.4 : std::min(T, 6.0);
            std::vector<MidiEvent> ev = {noteOn(0, 40), noteOff(S(t2), 40), noteOn(S(t2) + 1, 40), noteOff(S(t2 + 1.0), 40)};
            auto s = render(c, ev, t2 + 0.4);
            eng->fxBypass = false;
            double step = 0, usual = 0;
            for (size_t k = at(t2) - 200; k < at(t2) + 60; ++k) {
                const double d = std::fabs((double)s.L[k] - s.L[k - 1]);
                if (k >= at(t2) - 1) step = std::max(step, d); else usual = std::max(usual, d);
            }
            std::printf("same key again on %-11s: largest step %.4f (before it %.4f)\n", nm, step, usual);
            TK_CHECK(step < 2.0 * usual + 0.02, "%s: playing the key again jumps by %.3f (%.3f before)", nm, step, usual);
        }
    }
    // DRIVE just above 0 mixed the clean signal with the delayed oversampled one: a comb took the top octave away
    if (tk::section("fix.drive-comb")) {
        double v[5];
        const float x[5] = {0.0f, 0.1f, 0.17f, 0.25f, 0.4f};
        for (int k = 0; k < 5; ++k) {
            setPatch(c, patchByName("Downfall"));
            c->setParam(pDrive, x[k]); c->setParam(pSpace, 0.0f); c->setParam(pMotion, 0.0f);
            auto s = render(c, chordEvents({48}, 0.0, 0.6), 0.6);
            v[k] = bandDb(s, 8000, 16000, at(0.02), at(0.5)) - bandDb(s, 500, 3000, at(0.02), at(0.5));
        }
        std::printf("DRIVE 0 / 0.1 / 0.17 / 0.25 / 0.4: 8-16 kHz against 0.5-3 kHz %+.1f %+.1f %+.1f %+.1f %+.1f dB\n", v[0], v[1], v[2], v[3], v[4]);
        TK_CHECK(v[2] > v[0] - 3.0, "1 dB of DRIVE takes %.1f dB off the highs", v[0] - v[2]);      // 1.0: 9.3 dB
    }
    // letting a riser go dropped its HEAT and its share of SPACE within one block: 3.5 dB at the top of the rise
    if (tk::section("fix.riser-release")) {
        for (const char* nm : {"Rise Up", "Braam Rise"}) {
            const double end = patch(patchByName(nm)).riserBars * 2.0 + 0.02;
            double v[2];
            for (int e = 0; e < 2; ++e) {
                setPatch(c, patchByName(nm));
                auto s = render(c, chordEvents({48}, 0.0, e ? end : end + 2.0), end + 0.1);
                v[e] = rmsAt(s, end, end + 0.04);
            }
            std::printf("%s let go at the top: %+.1f dB against held, in the first 40 ms\n", nm, v[1] - v[0]);
            TK_CHECK(std::fabs(v[1] - v[0]) < 1.0, "%s: letting go drops the level at once (%+.1f dB)", nm, v[1] - v[0]);
        }
    }
#ifndef EPOCH_10
    // one bad sample: everything starts over, and the next note is the same as on a fresh instance
    if (tk::section("fix.nan")) {
        for (bool modern : {true, false}) {
            St run[2], after[2];
            for (int e = 0; e < 2; ++e) {          // the same course without and with the bad sample
                setPatch(c, patchByName("Titan Brass"), modern);
                render(c, chordEvents({48, 55, 60}, 0.0, 0.4), 0.5);
                if (e) eng->testPoison(); else render(c, {cc(0, 120, 0)}, 0.0053334);
                after[e] = render(c, {}, 0.5);
                run[e] = render(c, chordEvents({48, 55, 60}, 0.0, 1.0), 2.0);
            }
            const St &want = run[0], &got = run[1], &bad = after[1];
            const double hit = rmsAt(got, 0.0, 0.4) - rmsAt(want, 0.0, 0.4), tail = rmsAt(got, 1.3, 2.0) - rmsAt(want, 1.3, 2.0);
            std::printf("after a NaN (%s): next note %+.2f dB, its tail %+.2f dB\n", modern ? "MODERN" : "CLASSIC", hit, tail);
            TK_CHECK(finite(bad) && finite(got) && std::fabs(hit) < 0.5 && std::fabs(tail) < 4.0, "a NaN leaves its mark (hit %+.1f, tail %+.1f dB)", hit, tail);
        }
    }
#endif
    // CC123 (All Notes Off) is a release, CC120 (All Sound Off) is silence; 1.0 cut the sound on both
    if (tk::section("fix.cc123")) {
        setPatch(c, patchByName("Black Sun"));
        std::vector<MidiEvent> ev = chordEvents({36, 43}, 0.0, 9.0);
        ev.push_back(cc(S(4.0), 123, 0));
        auto s = render(c, ev, 7.0);
        const double d = rmsAt(s, 4.3, 4.6) - rmsAt(s, 3.5, 3.9);
        render(c, {}, 12.0);
        std::printf("CC123: %.1f dB after 0.45 s, %d voices left after the release\n", d, eng->voicesActive.load());
        TK_CHECK(d > -12.0 && eng->voicesActive.load() == 0, "CC123 is not a release (%.1f dB after 0.45 s)", d);
    }
    // a patch change replays the held keys in the order they were pressed: a mono patch took the highest key
    if (tk::section("fix.key-order")) {
        setPatch(c, patchByName("Horizon"));
        render(c, {noteOn(0, 64), noteOn(S(0.2), 40)}, 0.5);
        c->setParam(pPatch, patchToParam(patchByName("Octave Bass")));
        render(c, {}, 1.0);
        auto s = render(c, {}, 1.0);
        const double lo = bandDb(s, 30, 130, 0, at(1.0)), hi = bandDb(s, 150, 2000, 0, at(1.0));   // key 64 has nothing below 160 Hz
        std::printf("patch change to a mono patch with keys 64, 40 down: 30-130 Hz %.1f dB, above %.1f dB\n", lo, hi);
        TK_CHECK(lo > hi - 6.0, "the mono patch did not take the last key");
    }
    // RELEASE moved while the tail rings did nothing until the next note
    if (tk::section("fix.release-live")) {
        double v[2];
        for (int e = 0; e < 2; ++e) {
            setPatch(c, patchByName("Black Sun"));
            c->setParam(pSpace, 0.0f); c->setParam(pRelease, 0.8f);
            auto s = renderAuto(c, chordEvents({36, 43}, 0.0, 3.0), 6.0, e ? std::vector<Auto>{{3.5, pRelease, 0.1f}} : std::vector<Auto>{});
            v[e] = rmsAt(s, 5.0, 5.5);
        }
        std::printf("RELEASE turned down in the tail: %.1f -> %.1f dB 2 s later\n", v[0], v[1]);
        TK_CHECK(v[1] < v[0] - 20.0, "RELEASE does not reach ringing notes (%.1f vs %.1f dB)", v[1], v[0]);
    }
    // the display kept the last level and waveform after a reset
    if (tk::section("fix.reset-meter")) {
        setPatch(c, 0);
        render(c, chordEvents({48, 55}, 0.0, 2.0), 1.0);
        c->reset();
        double m = eng->outPeak.load();
        for (int k = 0; k < Engine::kScope; ++k) m = std::max(m, (double)std::fabs((float)eng->scopeL[k]));
        TK_CHECK(m == 0.0 && eng->voicesActive.load() == 0, "reset() leaves %.3f on the display", m);
    }
    // identical hits differed by up to 8.6 LU, because every note drew random oscillator phases
    if (tk::section("fix.same-hit", 8)) {
        int item = 0;
        for (const char* nm : {"Spiccato", "Braam", "Leviathan", "Impact Boom", "Sub Pressure", "Gallop", "Braam Stab", "Night Arp"}) {
            if (!tk::mine(item++)) continue;
            for (bool modern : {true, false}) {
                setPatch(c, patchByName(nm), modern);
                c->setParam(pSpace, 0.0f); c->setParam(pEcho, 0.0f);
                double lo = 1e9, hi = -1e9, llo = 1e9, lhi = -1e9;
                for (int k = 0; k < 6; ++k) {
                    auto s = render(c, chordEvents({36, 48}, 0.0, 0.5), 6.0);
                    const double v = rmsAt(s, 0.0, 0.4), b = bandDb(s, 30, 120, 0, at(0.4));
                    lo = std::min(lo, v); hi = std::max(hi, v); llo = std::min(llo, b); lhi = std::max(lhi, b);
                }
                std::printf("six equal hits on %-12s (%s): %.2f dB apart, 30-120 Hz %.2f dB\n", nm, modern ? "MODERN" : "CLASSIC", hi - lo, lhi - llo);
                TK_CHECK(hi - lo < 1.0 && lhi - llo < 1.5, "%s: equal hits are %.1f dB apart (lows %.1f dB)", nm, hi - lo, lhi - llo);
            }
        }
    }
    // ... but equal hits must not be copies of each other either (the machine-gun effect of fast repeats)
    if (tk::section("fix.repeat", 16)) {
        int item = 0;
        static const struct { const char* name; int note; } hits[] = {
            {"Spiccato", 48}, {"Gallop", 48}, {"Titan Brass", 48}, {"Harp Pluck", 48}, {"Braam Stab", 48}, {"Shriek", 72}, {"Braam", 48}, {"Leviathan", 48},
            {"Impact Boom", 48}, {"Downfall", 48}, {"Hybrid Braam", 48}, {"Downtune Hit", 31}, {"Djent Pulse", 48}, {"Riff Layer", 31}, {"Doom Organ", 48}, {"Octave Bass", 48}};
        for (const auto& h : hits) {
            if (!tk::mine(item++)) continue;
            for (bool modern : {true, false}) {
                setPatch(c, patchByName(h.name), modern);
                c->setParam(pSpace, 0.0f); c->setParam(pEcho, 0.0f); c->setParam(pShimmer, 0.0f);
                c->reset();
                std::vector<MidiEvent> ev;
                const int n = 10;
                for (int k = 0; k < n; ++k) { ev.push_back(noteOn(S(1.5 * k), h.note)); ev.push_back(noteOff(S(1.5 * k + 0.2), h.note)); }
                auto s = render(c, ev, 1.5 * n);
                double lo = 1e9, hi = -1e9, sum = 0;
                for (int k = 0; k < n; ++k) {
                    const double v = rmsAt(s, 1.5 * k, 1.5 * k + 0.3);
                    lo = std::min(lo, v); hi = std::max(hi, v);
                    if (k == 0) continue;
                    const float *x = s.L.data() + at(1.5 * (k - 1) + 0.003), *y = s.L.data() + at(1.5 * k + 0.003);
                    double best = 0;
                    for (int lag = -60; lag <= 60; lag += 2) {
                        double xy = 0, xx = 0, yy = 0;
                        for (int i = 0; i < 9600; ++i) { const double p = x[i], q = y[i + lag]; xy += p * q; xx += p * p; yy += q * q; }
                        best = std::max(best, xy / std::sqrt(xx * yy + 1e-30));
                    }
                    sum += best / (n - 1);
                }
                std::printf("ten equal notes on %-12s (%s): %.2f dB apart, each like the one before by %.2f\n", h.name, modern ? "MODERN" : "CLASSIC", hi - lo, sum);
                // Leviathan runs on in CLASSIC, as in 1.0 (there 2.4 dB apart): it lost up to 8 dB on sixteenths when each note started over
                TK_CHECK(hi - lo < (!modern && !std::strcmp(h.name, "Leviathan") ? 2.4 : 1.0), "%s: equal notes are %.1f dB apart", h.name, hi - lo);
                TK_CHECK(sum < 0.9, "%s: repeated notes are copies (correlation %.2f)", h.name, sum);
            }
        }
    }
    // white noise lost 3 dB per doubling of the sample rate: risers were duller and softer at 96 and 192 kHz
    if (tk::section("fix.noise-rate", 3)) {
        int item = 0;
        static const struct { const char* name; int note; double hold, from, to; } cases[] = {
            {"White Riser", 48, 8.0, 6.5, 8.0}, {"Rise Up", 48, 8.0, 6.5, 8.0}, {"Downtune Hit", 31, 1.0, 0.0, 0.06}};
        const double keep = sr;
        for (const auto& t : cases) {
            if (!tk::mine(item++)) continue;
            double hf[3], all[3];
            int q = 0;
            for (double fs : {48000.0, 96000.0, 192000.0}) {
                sr = fs;
                c->prepare(sr, 512);
                hf[q] = all[q] = 0;
                const int takes = t.to < 1.0 ? 8 : 1;     // 60 ms of noise: average a few
                setPatch(c, patchByName(t.name));
                c->setParam(pSpace, 0.0f); c->setParam(pEcho, 0.0f);
                for (int k = 0; k < takes; ++k) {
                    auto s = render(c, chordEvents({t.note}, 0.0, t.hold), takes > 1 ? 4.0 : t.to);
                    synth::Svf f[4];                      // 2-15 kHz
                    for (int i = 0; i < 4; ++i) {
                        f[i].setSampleRate((float)sr); f[i].setMode(i < 2 ? synth::Svf::HP : synth::Svf::LP); f[i].setQ(0.707f);
                        f[i].setCutoff(i < 2 ? 2000.0f : 15000.0f);
                    }
                    double e = 0;
                    for (size_t i = 0; i < at(t.to); ++i) {
                        float x = s.L[i];
                        for (auto& g : f) x = g.process(x);
                        if (i >= at(t.from)) e += (double)x * x;
                    }
                    hf[q] += e / (double)(at(t.to) - at(t.from)) / takes;
                    all[q] += std::pow(10.0, rmsAt(s, t.from, t.to) / 10.0) / takes;
                }
                hf[q] = 10.0 * std::log10(hf[q]); all[q] = 10.0 * std::log10(all[q]);
                ++q;
            }
            std::printf("%-12s at 48 / 96 / 192 kHz: 2-15 kHz %.1f / %.1f / %.1f dB, all %.1f / %.1f / %.1f dB\n", t.name, hf[0], hf[1], hf[2], all[0], all[1], all[2]);
            for (int k = 1; k < 3; ++k)
                TK_CHECK(std::fabs(hf[k] - hf[0]) < 1.0 && std::fabs(all[k] - all[0]) < 1.0, "%s: %+.1f dB of treble, %+.1f dB in all at %d kHz against 48 kHz", t.name,
                         hf[k] - hf[0], all[k] - all[0], 48 << k);
        }
        sr = keep;
        c->prepare(sr, 512);
    }
#ifndef EPOCH_10
    // ATTACK below the middle sharpened only the first step of a held pulse; every later one just got 4 dB quieter
    if (tk::section("fix.step-strike", 3)) {
        int item = 0;
        static const struct { const char* name; std::vector<int> keys; } pulses[] = {{"Hybrid Pulse", {36, 48, 55, 60}}, {"Gallop", {28}}, {"Djent Pulse", {28}}};
        for (const auto& t : pulses) {
            if (!tk::mine(item++)) continue;
            St s[2];
            for (int k = 0; k < 2; ++k) {
                setPatch(c, patchByName(t.name));
                c->setParam(pSpace, 0.0f); c->setParam(pEcho, 0.0f); c->setParam(pAttack, k ? 0.0f : 0.5f);
                s[k] = render(c, chordEvents(t.keys, 0.0, 4.0), 4.0);
            }
            // sharpness of a step: its first 6 ms against 30-70 ms. Steps 4-15 that sound (an accent in the pattern)
            const Patch& p = patch(patchByName(t.name));
            const double st = 0.125;
            double least = 1e9, sum = 0;
            int n = 0;
            for (int k = 4; k < 16; ++k) {
                if (p.acc[k % p.accLen] < 0.5f) continue;
                auto sharp = [&](const St& x) { return rmsAt(x, k * st, k * st + 0.006) - rmsAt(x, k * st + 0.03, k * st + 0.07); };
                const double d = sharp(s[1]) - sharp(s[0]);
                least = std::min(least, d); sum += d; ++n;
            }
            const double level = rmsAt(s[1], 0.5, 4.0) - rmsAt(s[0], 0.5, 4.0);
            std::printf("ATTACK to the left on %-12s: steps start %.1f dB sharper (at least %.1f, %d steps), level %+.1f dB\n", t.name, sum / std::max(1, n), least, n, level);
            TK_CHECK(n >= 4 && least > 3.0, "%s: ATTACK to the left leaves a step as it was (%+.1f dB)", t.name, least);
            TK_CHECK(level > -2.0, "%s: ATTACK to the left takes %.1f dB off", t.name, -level);
            // the clock of the steps starts again with reset(). Only a start inside a silent step shows it: a step that
            // sounds sets the clock itself (without the reset the strike grows without limit there).
            // Not bit for bit: a pulse oscillator starts from the width of the note before, which Djent Pulse shows (0.04)
            int silent = 0;
            while (silent < p.accLen && p.acc[silent] > 0.0f) ++silent;
            if (silent == p.accLen) continue;
            auto from = [&](PluginCore* q) {
                St x;
                x.L.assign(at(2.0), 0.0f); x.R = x.L;
                std::vector<MidiEvent> on;
                for (int k : t.keys) on.push_back(noteOn(0, k));
                for (size_t i = 0; i < x.L.size(); i += 256) {
                    Transport tr;
                    tr.valid = tr.playing = true; tr.bpm = 120.0;
                    tr.ppq = (double)silent * p.gateBeats + (double)i / sr * 2.0;
                    q->setTransport(tr);
                    q->setMidi(i ? nullptr : on.data(), i ? 0 : (int)on.size());
                    float* io[2] = {x.L.data() + i, x.R.data() + i};
                    const float* in[2] = {io[0], io[1]};
                    q->process(in, io, (int)std::min<size_t>(256, x.L.size() - i));
                }
                q->setMidi(nullptr, 0);
                return x;
            };
            std::unique_ptr<PluginCore> fresh(createPluginCore());
            fresh->prepare(sr, 512);
            setPatch(fresh.get(), patchByName(t.name));
            fresh->setParam(pSpace, 0.0f); fresh->setParam(pEcho, 0.0f); fresh->setParam(pAttack, 0.0f);
            fresh->reset();
            const St want = from(fresh.get());
            c->reset();
            const St again = from(c);
            double most = 0;
            for (size_t i = 0; i < want.L.size(); ++i) most = std::max({most, (double)std::fabs(again.L[i] - want.L[i]), (double)std::fabs(again.R[i] - want.R[i])});
            std::printf("  a start in the silent step %d after a reset: %.1f dBFS, %.5f from a new instance\n", silent + 1, rmsAt(want, 0.0, 2.0), most);
            TK_CHECK(finite(again) && most < 0.1 && rmsAt(want, 0.0, 2.0) > -40.0, "%s: after a reset a start in a silent step differs by %.3f from a new instance", t.name, most);
        }
    }
    // the fixed start phases of Braam Stab had less weight than the random ones of 1.0 had on average
    if (tk::section("fix.braam-weight", 3)) {
        static const double f[8] = {20, 80, 160, 320, 640, 1280, 2560, 5120};
        // mean of 48 hits on 1.0 (velocity 100, held 0.6 s, the first 2.5 s), as bandDb() gives it
        static const struct { std::vector<int> keys; double v10[7]; } ref[] = {
            {{36, 48}, {42.2, 40.0, 37.4, 38.5, 35.7, 29.0, 19.2}}, {{36}, {40.9, 34.0, 35.0, 33.9, 29.1, 21.4, 11.3}}, {{40, 52}, {38.8, 41.3, 41.0, 40.0, 36.9, 30.4, 21.0}}};
        int item = 0;
        for (const auto& r : ref) {
            if (!tk::mine(item++)) continue;
            setPatch(c, patchByName("Braam Stab"), false);
            double mean[7] = {}, worst = 0;
            for (int k = 0; k < kHitVariants; ++k) {
                const St s = render(c, chordEvents(r.keys, 0.0, 0.6), 8.0);
                for (int b = 0; b < 7; ++b) {
                    const double d = bandDb(s, f[b], f[b + 1], 0, at(2.5)) - r.v10[b];
                    mean[b] += d / kHitVariants; worst = std::max(worst, std::fabs(d));
                }
            }
            double off = 0;
            for (double m : mean) off = std::max(off, std::fabs(m));
            std::printf("Braam Stab on %d%s against the average hit of 1.0: 20-80 Hz %+.1f dB, other octaves %+.1f %+.1f %+.1f %+.1f %+.1f %+.1f, one hit at most %.1f\n", r.keys[0],
                        r.keys.size() > 1 ? "+oct" : "", mean[0], mean[1], mean[2], mean[3], mean[4], mean[5], mean[6], worst);
            TK_CHECK(std::fabs(mean[0]) < 1.5 && off < 2.0 && worst < 3.5, "Braam Stab sounds different from 1.0: lows %+.1f dB, an octave %.1f dB, one hit %.1f dB", mean[0], off, worst);
        }
    }
    // loud noise went over 0 dBFS between the samples: the limiter only sees the samples
    if (tk::section("fix.true-peak", 20)) {
        int item = 0;
        static const std::vector<int> four = {48, 55, 60, 64}, low4 = {36, 43, 48, 55}, six = {36, 43, 48, 55, 60, 64}, eight = {36, 40, 43, 48, 52, 55, 60, 64},
                                      low8 = {28, 31, 35, 40, 43, 47, 52, 55}, high8 = {60, 64, 67, 72, 76, 79, 84, 88};
        static const struct { const char* name; const std::vector<int>& keys; double hold; int vel; double fs; } loud[] = {
            {"White Riser", four, 15.0, 100, 48000}, {"White Riser", four, 15.0, 127, 48000}, {"White Riser", eight, 15.0, 127, 48000}, {"White Riser", high8, 15.0, 110, 48000}, {"White Riser", eight, 15.0, 127, 44100},
            {"Rise Up", four, 15.0, 100, 48000}, {"Rise Up", four, 15.0, 127, 48000}, {"Rise Up", eight, 15.0, 127, 48000}, {"Rise Up", eight, 15.0, 127, 44100}, {"Rise Up", low4, 15.0, 127, 44100},
            {"Downtune Hit", eight, 3.0, 127, 48000}, {"Downtune Hit", six, 3.0, 127, 44100}, {"Whoosh", high8, 15.0, 127, 48000}, {"Whoosh", high8, 15.0, 127, 44100},
            {"Impact Boom", four, 3.0, 127, 48000}, {"Impact Boom", eight, 3.0, 127, 44100}, {"Downfall", low8, 4.0, 127, 48000}, {"Downfall", eight, 4.0, 127, 44100}, {"Anvil", low8, 4.0, 127, 44100}, {"Hybrid Braam", high8, 4.0, 127, 48000}};
        const double keep = sr;
        for (const auto& t : loud) {
            if (!tk::mine(item++)) continue;
            sr = t.fs;
            c->prepare(sr, 512);
            setPatch(c, patchByName(t.name));
            std::vector<MidiEvent> ev;
            for (int k : t.keys) { ev.push_back(noteOn(0, k, t.vel)); }
            for (int k : t.keys) { ev.push_back(noteOff(S(t.hold), k)); }
            const St s = render(c, ev, t.hold + 1.0);
            const double tp = truePeakDb(s);
            std::printf("%-12s, %d notes from %d at velocity %d, %.1f kHz: sample peak %.2f dBFS, true peak %.2f dBTP\n", t.name, (int)t.keys.size(), t.keys[0], t.vel, t.fs / 1000.0, peakDb(s), tp);
            TK_CHECK(tp < 0.0, "%s, %d notes from %d at velocity %d, %.1f kHz: %.2f dBTP", t.name, (int)t.keys.size(), t.keys[0], t.vel, t.fs / 1000.0, tp);
        }
        sr = keep;
        c->prepare(sr, 512);
    }
    // the MODERN hall was narrower than the one of 1.0
    if (tk::section("fix.hall-width")) {
        double sum = 0;
        for (const char* nm : {"Horizon", "Ash Choir", "Velvet", "Neon Rain"}) {
            setPatch(c, patchByName(nm));
            c->setParam(pEcho, 0.0f);
            const St s = render(c, chordEvents({48, 55, 60, 64}, 0.0, 4.0), 9.0);
            double m = 0, d = 0;
            for (size_t i = at(7.2); i < s.L.size(); ++i) { const double a = s.L[i], b = s.R[i]; m += (a + b) * (a + b); d += (a - b) * (a - b); }
            sum += 10.0 * std::log10((d + 1e-20) / (m + 1e-20)) / 4.0;
        }
        std::printf("tail of the MODERN hall: side against mid %.2f dB (average of four pads)\n", sum);
        TK_CHECK(sum > -3.6 && sum < -2.6, "the tail of the hall has side / mid %.2f dB", sum);
    }
#endif
    // the modulated reverb lines crackled at every sample they crossed (first-order all-pass interpolation)
    if (tk::section("fix.verb-noise")) {
        ShimmerVerb rv;
        rv.prepare((float)sr);
        rv.setSize(0.8f); rv.setDecay(6.0f); rv.setDamping(0.2f); rv.setPreDelay(0.0f); rv.setLowCut(20.0f); rv.setShimmer(0.0f, 12.0f);
        rv.reset();
        St s;
        const size_t len = at(6.0);
        s.L.resize(len); s.R.resize(len);
        for (size_t k = 0; k < len; ++k) {
            const float x = 0.1f * std::fmin(1.0f, (float)k / 4800.0f) * (float)std::sin(2.0 * 3.14159265358979 * 6000.0 * (double)k / sr);
            rv.process(x, x, s.L[k], s.R[k]);
        }
        const double n = bandDb(s, 8000, 20000, at(3.0), at(6.0)) - bandDb(s, 5900, 6100, at(3.0), at(6.0));
        std::printf("6 kHz tone in the CLASSIC reverb: 8-20 kHz noise %.1f dB under it\n", -n);
        TK_CHECK(n < -75.0, "the reverb crackles: noise only %.1f dB under a tone", -n);
    }
}
