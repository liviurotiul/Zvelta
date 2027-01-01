// Plastikeys factory patches. Engine settings are fixed here; the 10
// macro knobs tweak them. trimDb is the level of v1.0 / v1.1 (held chord or note at velocity 100 -> about
// -18 dBFS RMS); the loudness-matched levels of RESPONSE = FULL are in the table at the end.
#include <initializer_list>
#include "plastikeys_engine.h"

namespace pk {
namespace {

EnvDef env(float start, std::initializer_list<Stage> st, int sus = -1, float relMs = -1, float relTgt = 0) {
    EnvDef e;
    e.start = start;
    for (const Stage& s : st) if (e.n < 3) e.st[e.n++] = s;
    e.sus = sus;
    e.relMs = relMs;
    e.relTgt = relTgt;
    return e;
}
EnvDef flat(float level) { return env(level, {}); }

LineDef line(Wave a, float semis, EnvDef dcw, EnvDef dca, float level = 1.0f) {
    LineDef l;
    l.a = l.b = a;
    l.semis = semis;
    l.dcw = dcw;
    l.dca = dca;
    l.level = level;
    return l;
}

struct Table {
    PatchDef p[36];
    int n = 0;
    PatchDef& add(const char* name, const char* cat) {
        PatchDef& d = p[n++];
        d.name = name;
        d.cat = cat;
        return d;
    }
    Table();
};

// copies line 1 into line 2 for 1+1' and single-line patches (doubling via DETUNE)
void finish(PatchDef& d) {
    if (d.lines == LineMode::Double || d.lines == LineMode::Single) d.l2 = d.l1;
}

// {trim, BRIGHT correction at 0, 25, 75, 100 %} per patch, dB
void levels(Table& t) {
    struct Lv { float trim, bright[4]; };
    static const Lv lv[] = {
        {-4.9f, {0.0f, 0.0f, 0.0f, 0.0f}},           // PD Bass
        {-4.4f, {1.3f, 0.0f, -1.3f, -1.6f}},         // Reso Bass
        {-2.0f, {0.0f, 0.0f, 0.0f, -1.2f}},          // Sub Pulse
        {-0.4f, {3.1f, 0.0f, 0.0f, 0.0f}},           // Riddim Bass
        {-2.8f, {0.0f, 0.0f, 0.0f, 1.7f}},           // Ring Bass
        {3.9f, {-1.3f, 1.4f, -1.0f, -1.6f}},         // Reso Lead
        {-6.1f, {0.0f, 0.0f, 0.0f, 0.0f}},           // Noise Lead
        {-5.5f, {2.5f, 0.0f, 0.0f, 0.0f}},           // Toy Lead
        {1.0f, {-3.7f, -2.1f, 1.0f, 1.8f}},          // Synth Reed
        {-7.3f, {0.0f, 0.0f, 0.0f, 0.0f}},           // Digi EP
        {-7.8f, {0.0f, 0.0f, 0.0f, 1.3f}},           // Vibes
        {-10.2f, {0.0f, 0.8f, 0.0f, 0.0f}},          // Harpsi
        {-5.9f, {0.0f, 0.0f, 0.0f, 0.0f}},           // Toy Piano
        {-5.9f, {-2.4f, -1.3f, 1.1f, 2.2f}},         // Home Organ
        {-0.2f, {0.0f, 0.0f, 0.0f, 0.0f}},           // Ring Clav
        {-11.1f, {0.0f, 1.1f, 0.0f, 0.0f}},          // Digi Brass
        {-5.2f, {-1.6f, -1.3f, 0.0f, 0.0f}},         // Glass Pad
        {-12.9f, {0.0f, 0.0f, 0.0f, 0.0f}},          // Digi Strings
        {-7.5f, {-4.5f, -2.4f, 0.0f, 0.0f}},         // Dark Choir
        {-13.4f, {1.6f, 0.0f, 0.0f, 0.0f}},          // Vapor Pad
        {-6.5f, {0.0f, 0.0f, 0.0f, 0.0f}},           // PD Bell
        {-1.4f, {2.1f, 0.0f, 0.0f, 0.0f}},           // Reso Pluck
        {-7.5f, {0.0f, 0.8f, 0.0f, 0.0f}},           // Gate Pad
        {-3.1f, {-0.8f, 0.0f, 0.0f, 0.0f}},          // Fretless
        {-7.2f, {0.0f, 0.0f, 0.0f, 0.0f}},           // Drop Grind
        {1.7f, {0.0f, 0.0f, 0.0f, 0.0f}},            // Mute Stab
        {-8.5f, {2.9f, 2.6f, 0.0f, 0.0f}},           // Wire Bass
        {-2.0f, {1.5f, 0.9f, 0.0f, 0.0f}},           // Laser Lead
        {-8.0f, {0.0f, 0.0f, 0.0f, 0.0f}},           // Doom Organ
        {-5.7f, {-4.4f, -2.0f, 0.0f, 0.0f}},         // Ghost Choir
        {-10.8f, {0.0f, 0.0f, 0.0f, 0.0f}},          // Neon Strings
        {-8.6f, {0.0f, 0.0f, 0.0f, 0.0f}},           // Arena Brass
        {2.0f, {-1.7f, -1.7f, 2.5f, 5.0f}},          // Arcade Arp
        {-3.8f, {0.9f, 0.0f, 0.0f, 0.0f}},           // Glass Rain
        {-3.0f, {2.4f, 0.0f, 0.0f, 0.0f}},           // Pocket Tune
        {-6.0f, {-1.5f, 0.0f, 0.0f, 0.0f}},          // Dead Battery
    };
    static_assert(sizeof lv / sizeof lv[0] == 36, "one line per patch");
    // level correction of SPEAKER at 50, 75, 100 %, dB. Basses have none: a small speaker has no lows
    static const float spk[][3] = {
        {0.0f, 0.0f, 0.0f}, // PD Bass
        {0.0f, 0.0f, 0.0f}, // Reso Bass
        {0.0f, 0.0f, 0.0f}, // Sub Pulse
        {0.0f, 0.0f, 0.0f}, // Riddim Bass
        {0.0f, 0.0f, 0.0f}, // Ring Bass
        {-1.5f, -2.6f, -2.8f}, // Reso Lead
        {-1.3f, -1.9f, -1.3f}, // Noise Lead
        {-1.6f, -2.5f, -2.1f}, // Toy Lead
        {-2.0f, -2.8f, -2.6f}, // Synth Reed
        {-0.8f, -1.6f, -0.3f}, // Digi EP
        {-0.9f, -1.8f, 0.1f}, // Vibes
        {-0.6f, -1.1f, 0.1f}, // Harpsi
        {-1.4f, -2.6f, -3.0f}, // Toy Piano
        {-0.7f, -1.4f, -0.0f}, // Home Organ
        {-1.3f, -2.4f, -2.5f}, // Ring Clav
        {-0.8f, -1.6f, -0.6f}, // Digi Brass
        {-1.2f, -2.6f, -3.1f}, // Glass Pad
        {-0.9f, -1.9f, -0.2f}, // Digi Strings
        {-1.6f, -3.1f, -4.3f}, // Dark Choir
        {-1.2f, -2.3f, 0.4f}, // Vapor Pad
        {-2.6f, -4.2f, -5.1f}, // PD Bell
        {-0.4f, -0.7f, -0.1f}, // Reso Pluck
        {-0.6f, -1.0f, -0.2f}, // Gate Pad
        {0.0f, 0.0f, 0.0f}, // Fretless
        {0.0f, 0.0f, 0.0f}, // Drop Grind
        {0.0f, 0.0f, 0.0f}, // Mute Stab
        {0.0f, 0.0f, 0.0f}, // Wire Bass
        {-1.8f, -2.8f, -2.8f}, // Laser Lead
        {-1.1f, -1.7f, -1.4f}, // Doom Organ
        {-1.7f, -3.2f, -4.1f}, // Ghost Choir
        {-1.0f, -2.1f, -1.9f}, // Neon Strings
        {-0.9f, -1.8f, -0.8f}, // Arena Brass
        {0.3f, 0.3f, 0.9f}, // Arcade Arp
        {-1.5f, -3.0f, -4.0f}, // Glass Rain
        {0.0f, -0.2f, 0.0f}, // Pocket Tune
        {-1.0f, -1.8f, -1.4f}, // Dead Battery
    };
    for (int i = 0; i < t.n; ++i) {
        for (int k = 0; k < 3; ++k) t.p[i].speakerDb[k] = spk[i][k];
        t.p[i].trimFull = lv[i].trim - speakerLevelDb(t.p[i], t.p[i].speaker);   // the factory setting keeps its level
        if (i >= 24) t.p[i].trimDb = t.p[i].trimFull;   // no older version had them: the same level in CLASSIC
        for (int k = 0; k < 4; ++k) t.p[i].brightDb[k] = lv[i].bright[k];
    }
}

Table::Table() {
    // ================================================================= BASS
    {   // 1. squelchy, fat bass for layering under drop-tuned guitars
        PatchDef& d = add("PD Bass", "BASS");
        d.vmode = VMode::Legato;
        d.lines = LineMode::Double;
        d.detune = 8;
        d.l1 = line(Saw, -12, env(0, {{0.92f, 1.5f}, {0.30f, 320}}, 1, 150, 0), env(0, {{1, 1}, {0.78f, 700}}, 1));
        d.l1.kfW = 3;
        d.relMs = 70;
        d.velAmp = 0.35f; d.velDcw = 0.2f;
        d.driveDb = 3; d.toneHz = 12000;
        d.lfoHz = 5.5f;
        d.mod.dcw = 0.35f;
        d.trimDb = -6.7f;
        finish(d);
    }
    {   // 2. resonant, acid-like sweep bass
        PatchDef& d = add("Reso Bass", "BASS");
        d.vmode = VMode::Legato;
        d.glideMs = 45;
        d.lines = LineMode::Dual;
        d.l1 = line(Reso1, -12, env(0, {{0.85f, 1}, {0.15f, 240}}, 1, 100, 0), env(0, {{1, 1}, {0.7f, 900}}, 1));
        d.l1.kfW = 4;
        d.l2 = line(Square, -12, flat(0.10f), env(0, {{1, 1}, {0.7f, 900}}, 1), 0.6f);
        d.relMs = 60;
        d.velAmp = 0.3f; d.velDcw = 0.25f;
        d.driveDb = 4; d.toneHz = 10000;
        d.mod.dcw = 0.3f;
        d.trimDb = -6.1f;
    }
    {   // 3. clean sub with a pick click, tight
        PatchDef& d = add("Sub Pulse", "BASS");
        d.vmode = VMode::Legato;
        d.lines = LineMode::Dual;
        d.l1 = line(DSine, -12, flat(0.25f), env(0, {{1, 1}}, 0));
        d.l2 = line(Pulse, 12, env(0.9f, {{0, 35}}), env(0, {{0.55f, 0.5f}, {0, 60}}));
        d.relMs = 40;
        d.velAmp = 0.4f; d.velDcw = 0;
        d.toneHz = 8000;
        d.mod.l2Floor = 0.35f; d.mod.dcwL2 = 0.5f;
        d.trimDb = -4.5f;
    }
    {   // 4. home-keyboard rock-preset square bass, short and gritty
        PatchDef& d = add("Riddim Bass", "BASS");
        d.vmode = VMode::Mono;
        d.lines = LineMode::Single;
        d.l1 = line(Square, -12, flat(0.55f), env(0, {{1, 1}, {0, 650}}));
        d.relMs = 50;
        d.velAmp = 0.3f; d.velDcw = 0.1f;
        d.crunch = 0.65f; d.toneHz = 5000;
        d.lfoHz = 6.0f;
        d.mod.vib = 20;
        d.trimDb = -1.4f;
        finish(d);
    }
    {   // 5. metallic, industrial growl
        PatchDef& d = add("Ring Bass", "BASS");
        d.vmode = VMode::Legato;
        d.lines = LineMode::Ring;
        d.ringMix = 0.7f;
        d.l1 = line(SawPulse, -12, env(0.8f, {{0.45f, 400}}, 0), env(0, {{1, 1}, {0.85f, 300}}, 1));
        d.l2 = line(Square, 0, flat(0.6f), flat(1));
        d.relMs = 60;
        d.velAmp = 0.3f; d.velDcw = 0.2f;
        d.driveDb = 6; d.toneHz = 9000;
        d.mod.l2Pitch = 7;
        d.trimDb = -2.8f;
    }
    // ================================================================= LEAD
    {   // 6. singing resonant lead
        PatchDef& d = add("Reso Lead", "LEAD");
        d.vmode = VMode::Legato;
        d.glideMs = 70;
        d.lines = LineMode::Double;
        d.detune = 6;
        d.l1 = line(Reso2, 0, env(0, {{0.35f, 5}, {0.62f, 1200}}, 1), env(0, {{1, 3}, {0.9f, 300}}, 1));
        d.l1.kfW = 5;
        d.relMs = 180;
        d.lfoHz = 5.6f; d.lfoDelayMs = 450; d.lfoFadeMs = 300; d.lfoVib = 14;
        d.chorusMix = 0.25f;
        d.delayBeats = 0.75f; d.delayMix = 0.18f; d.delayFb = 0.35f;
        d.revMix = 0.15f; d.revRt = 1.8f;
        d.mod.vib = 30; d.mod.lfoDcw = 0.08f;
        d.trimDb = 3.0f;
        finish(d);
    }
    {   // 7. screaming noise-modulated lead for metal solos and guitar doubling
        PatchDef& d = add("Noise Lead", "LEAD");
        d.vmode = VMode::Legato;
        d.glideMs = 30;
        d.lines = LineMode::Dual;
        d.detune = 9;
        d.l1 = line(Saw, 0, flat(0.85f), env(0, {{1, 2}}, 0));
        d.l1.noise = 0.12f;
        d.l2 = line(SawPulse, 0, flat(0.8f), env(0, {{1, 2}}, 0));
        d.relMs = 120;
        d.lfoHz = 5.8f; d.lfoDelayMs = 300; d.lfoFadeMs = 200; d.lfoVib = 10;
        d.driveDb = 9; d.toneHz = 8500;
        d.delayBeats = 1.0f; d.delayMix = 0.22f; d.delayFb = 0.3f;
        d.revMix = 0.12f;
        d.mod.noise = 0.25f; d.mod.vib = 15;
        d.trimDb = -8.1f;
    }
    {   // 8. calculator "fantasy" lead (a plain square: a SQUARE/PULSE cycle pair sounded an octave low)
        PatchDef& d = add("Toy Lead", "LEAD");
        d.vmode = VMode::Mono;
        d.lines = LineMode::Single;
        d.l1 = line(Square, 0, flat(0.7f), env(0, {{1, 2}, {0.6f, 1500}}, 1));
        d.relMs = 300;
        d.lfoHz = 6.8f; d.lfoVib = 22; d.lfoFadeMs = 60;
        d.crunch = 0.55f; d.toneHz = 4500;
        d.mod.trem = 0.4f;
        d.trimDb = -6.0f;
        finish(d);
    }
    {   // 9. reedy, nasal 80s solo voice
        PatchDef& d = add("Synth Reed", "LEAD");
        d.vmode = VMode::Legato;
        d.glideMs = 25;
        d.lines = LineMode::Dual;
        d.l1 = line(Pulse, 0, env(0.12f, {{0.48f, 80}, {0.38f, 500}}, 1), env(0, {{1, 15}, {0.95f, 300}}, 1));
        d.l2 = line(DSine, 0, flat(0.3f), env(0, {{1, 15}, {0.95f, 300}}, 1), 0.5f);
        d.relMs = 120;
        d.lfoHz = 5.4f; d.lfoDelayMs = 350; d.lfoFadeMs = 250; d.lfoVib = 12;
        d.velAmp = 0.45f; d.velDcw = 0.25f;
        d.chorusMix = 0.2f;
        d.revMix = 0.15f;
        d.mod.vib = 25;
        d.trimDb = 1.9f;
    }
    // ================================================================= KEYS
    {   // 10. classic chorused digital EP
        PatchDef& d = add("Digi EP", "KEYS");
        d.lines = LineMode::Dual;
        d.l1 = line(Saw, 0, env(0, {{0.55f, 1}, {0, 1100}}), env(0, {{1, 1}, {0, 4500}}));
        d.l1.kfW = 6; d.l1.kfA = 5;
        d.l2 = line(Reso3, 24, env(0.5f, {{0.1f, 250}}), env(0, {{0.4f, 0.5f}, {0, 300}}));
        d.l2.kfA = 5;
        d.relMs = 280;
        d.velAmp = 0.6f; d.velDcw = 0.3f; d.velL2 = 0.5f;
        d.lfoHz = 4.8f;
        d.chorusMix = 0.45f;
        d.revMix = 0.15f;
        d.mod.trem = 0.35f;
        d.trimDb = -6.5f;
    }
    {   // 11. PD vibraphone with motor tremolo
        PatchDef& d = add("Vibes", "KEYS");
        d.lines = LineMode::Dual;
        d.l1 = line(DSine, 0, env(0.35f, {{0.05f, 600}}), env(0, {{1, 0.5f}, {0, 3500}}));
        d.l1.kfW = 2; d.l1.kfA = 5;
        d.l2 = line(Saw, 24, env(0.4f, {{0, 120}}), env(0, {{0.3f, 0.5f}, {0, 150}}));
        d.l2.kfW = 2; d.l2.kfA = 5;
        d.relMs = 400;
        d.velAmp = 0.55f; d.velDcw = 0.25f;
        d.lfoHz = 5.5f; d.lfoAmp = 0.25f;
        d.chorusMix = 0.25f;
        d.revMix = 0.22f; d.revRt = 2.2f;
        d.mod.trem = 0.25f;
        d.trimDb = -6.8f;
    }
    {   // 12. bright, plucked digital harpsichord
        PatchDef& d = add("Harpsi", "KEYS");
        d.lines = LineMode::Double;
        d.detune = 4;
        d.l1 = line(SawPulse, 0, env(0.95f, {{0.55f, 90}, {0.35f, 900}}), env(0, {{1, 0.5f}, {0, 2200}}));
        d.l1.kfW = 4; d.l1.kfA = 6;
        d.relMs = 120;
        d.velAmp = 0.25f; d.velDcw = 0.15f;
        d.revMix = 0.14f; d.revRt = 1.4f;
        d.mod.dcw = 0.3f;
        d.trimDb = -9.6f;
        finish(d);
    }
    {   // 13. lo-fi sampler toy piano
        PatchDef& d = add("Toy Piano", "KEYS");
        d.lines = LineMode::Dual;
        d.l1 = line(DSine, 12, env(0.7f, {{0.2f, 400}}), env(0, {{1, 0.5f}, {0, 1800}}));
        d.l1.kfW = 3; d.l1.kfA = 6;
        d.l2 = line(Pulse, 12 + 17 + 0.6f, flat(0.5f), env(0, {{0.45f, 0.5f}, {0, 120}}));
        d.l2.kfA = 6;
        d.relMs = 200;
        d.velAmp = 0.5f; d.velDcw = 0.2f;
        d.lfoHz = 6.0f;
        d.crunch = 0.85f; d.toneHz = 6000;
        d.revMix = 0.2f; d.revRt = 1.0f;
        d.mod.vib = 25;
        d.trimDb = -4.7f;
    }
    {   // 14. cheap home-keyboard organ
        PatchDef& d = add("Home Organ", "KEYS");
        d.lines = LineMode::Dual;
        d.l1 = line(Organ, 0, flat(0.5f), env(0, {{1, 3}}, 0));
        d.l2 = line(Pulse, 24, flat(1.0f), env(0, {{0.15f, 0.3f}, {0, 10}}));
        d.relMs = 40;
        d.velAmp = 0; d.velDcw = 0;
        d.lfoHz = 6.2f; d.lfoVib = 9; d.lfoFadeMs = 100;
        d.crunch = 0.45f; d.toneHz = 7000;
        d.chorusMode = ChorusMode::Ensemble; d.chorusMix = 0.4f;
        d.revMix = 0.12f;
        d.mod.trem = 0.3f; d.mod.vib = 6;
        d.trimDb = -6.4f;
    }
    {   // 15. ring-mod clav with a funky bite
        PatchDef& d = add("Ring Clav", "KEYS");
        d.lines = LineMode::Ring;
        d.ringMix = 0.6f;   // design: 1.0; some dry pulse gives the clav body and a monotonic BRIGHT
        d.l1 = line(Saw, 0, env(0.95f, {{0.2f, 260}}), env(0, {{1, 0.5f}, {0.5f, 250}, {0.35f, 1200}}, 2));
        d.l2 = line(Square, 12, flat(0.6f), flat(1));
        d.relMs = 35;
        d.velAmp = 0.6f; d.velDcw = 0.3f;
        d.lfoHz = 5.5f;
        d.driveDb = 2; d.toneHz = 10000;
        d.revMix = 0.08f;
        d.mod.lfoDcw = 0.3f;
        d.trimDb = 1.2f;
    }
    // ================================================================= PAD / BRASS
    {   // 16. brass ensemble swell-and-settle
        PatchDef& d = add("Digi Brass", "PAD/BRASS");
        d.lines = LineMode::Dual;
        d.detune = 7;
        const EnvDef dcw = env(0.15f, {{0.85f, 60}, {0.55f, 350}}, 1, 200, 0.10f);
        const EnvDef dca = env(0, {{1, 25}, {0.85f, 400}}, 1);
        d.l1 = line(SawPulse, 0, dcw, dca);
        d.l2 = line(Saw, 0, dcw, dca);
        d.l1.kfW = d.l2.kfW = 4; d.l1.kfA = d.l2.kfA = 3;
        d.relMs = 220;
        d.pitchEnvSt = -0.4f; d.pitchEnvMs = 50;
        d.velAmp = 0.5f; d.velDcw = 0.2f;
        d.lfoHz = 5.2f; d.lfoDelayMs = 600; d.lfoFadeMs = 400; d.lfoVib = 6;
        d.chorusMix = 0.35f;
        d.revMix = 0.18f;
        d.mod.vib = 20;
        d.trimDb = -10.6f;
    }
    {   // 17. shimmering resonant pad
        PatchDef& d = add("Glass Pad", "PAD/BRASS");
        d.lines = LineMode::Double;
        d.detune = 9;
        d.l1 = line(Reso3, 0, env(0.20f, {{0.62f, 1500}}, 0, 2000, 0.20f), env(0, {{1, 900}}, 0));
        d.l1.kfW = 4;
        d.relMs = 2600;
        d.lfoHz = 0.18f; d.lfoDcw = 0.12f; d.lfoVib = 3; d.lfoRand = true;
        d.chorusMode = ChorusMode::Ensemble; d.chorusMix = 0.6f;
        d.revMix = 0.35f; d.revRt = 4.5f;
        d.mod.dcw = 0.35f;
        d.trimDb = -2.7f;
        finish(d);
    }
    {   // 18. 80s digital string ensemble
        PatchDef& d = add("Digi Strings", "PAD/BRASS");
        d.lines = LineMode::Dual;
        d.detune = 10;
        const EnvDef dcw = env(0.30f, {{0.45f, 600}}, 0, 800, 0.2f);
        const EnvDef dca = env(0, {{1, 380}}, 0);
        d.l1 = line(Saw, 0, dcw, dca);
        d.l2 = line(SawPulse, 0, dcw, dca);
        d.relMs = 1300;
        d.lfoHz = 5.0f; d.lfoDelayMs = 700; d.lfoFadeMs = 500; d.lfoVib = 7;
        d.chorusMode = ChorusMode::Ensemble; d.chorusMix = 0.7f;
        d.revMix = 0.25f; d.revRt = 3.0f;
        d.mod.dcw = 0.3f; d.mod.dcwL2 = 0.3f; d.mod.vib = 8;
        d.trimDb = -13.2f;
    }
    {   // 19. digital choir for cinematic and doom beds
        PatchDef& d = add("Dark Choir", "PAD/BRASS");
        d.lines = LineMode::Dual;
        d.l1 = line(Choir, 0, flat(0.8f), env(0, {{1, 650}}, 0));
        d.l2 = line(DSine, -12, flat(0.2f), env(0, {{1, 650}}, 0), 0.28f);
        d.relMs = 2200;
        d.velAmp = 0.3f;
        d.lfoHz = 4.6f; d.lfoDelayMs = 1000; d.lfoFadeMs = 600; d.lfoVib = 5;
        d.crunch = 0.3f;
        d.chorusMode = ChorusMode::Ensemble; d.chorusMix = 0.55f;
        d.revMix = 0.4f; d.revRt = 5.0f;
        d.mod.dcw = 0.2f; d.mod.l2Level = 0.3f;
        d.trimDb = -1.8f;
    }
    {   // 20. nostalgic, tape-warbled lo-fi pad
        PatchDef& d = add("Vapor Pad", "PAD/BRASS");
        d.lines = LineMode::Double;
        d.detune = 12;
        d.l1 = line(Square, 0, env(0, {{0.6f, 4000}}, 0), env(0, {{1, 1200}}, 0));
        d.relMs = 3000;
        d.lfoHz = 0.45f; d.lfoVib = 7; d.lfoRand = true;
        d.crunch = 0.7f; d.toneHz = 6000;
        d.chorusMix = 0.5f;
        d.revMix = 0.45f; d.revRt = 4.0f;
        d.mod.vib = 12;
        d.trimDb = -11.2f;
        finish(d);
    }
    // ================================================================= PLUCK / BELL
    {   // 21. clangorous digital bell
        PatchDef& d = add("PD Bell", "PLUCK/BELL");
        d.lines = LineMode::Ring;
        d.ringMix = 0.85f;
        d.l1 = line(Saw, 12, env(0.6f, {{0.15f, 800}}), env(0, {{1, 0.5f}, {0, 5200}}));
        d.l1.kfA = 6; d.l1.kfW = 6;   // darker towards the top: keeps the ring product clean at C6-C7
        d.l2 = line(Square, 12 + 21 + 0.69f, flat(0.3f), flat(1));
        d.l2.kfW = 6;
        d.relMs = 1800;
        d.velAmp = 0.55f; d.velDcw = 0.2f;
        d.lfoHz = 7.0f;
        d.toneHz = 9000;
        d.chorusMix = 0.2f;
        d.revMix = 0.35f; d.revRt = 3.5f;
        d.mod.trem = 0.3f;
        d.trimDb = -0.9f;
    }
    {   // 22. tight resonant pluck for arps
        PatchDef& d = add("Reso Pluck", "PLUCK/BELL");
        d.lines = LineMode::Double;
        d.detune = 5;
        d.l1 = line(Reso1, 0, env(0.95f, {{0.1f, 180}}), env(0, {{1, 0.5f}, {0, 700}}));
        d.l1.kfW = 5; d.l1.kfA = 4;
        d.relMs = 250;
        d.velAmp = 0.5f; d.velDcw = 0.25f;
        d.delayBeats = 0.75f; d.delayMix = 0.3f; d.delayFb = 0.4f;
        d.revMix = 0.15f;
        d.mod.dcw = 0.4f;
        d.trimDb = 1.3f;
        finish(d);
    }
    // ================================================================= FX
    {   // 23. tempo-gated stutter pad for breakdowns
        PatchDef& d = add("Gate Pad", "FX");
        d.lines = LineMode::Dual;
        d.detune = 6;
        d.l1 = line(SawPulse, 0, flat(0.5f), env(0, {{1, 5}}, 0));
        d.l2 = line(Reso2, 0, flat(0.5f), env(0, {{1, 5}}, 0));
        d.relMs = 400;
        d.gateBeats = 0.25f; d.gateDepth = 1.0f;
        d.chorusMode = ChorusMode::Ensemble; d.chorusMix = 0.4f;
        d.revMix = 0.3f;
        d.mod.gateSwitch = true;
        d.trimDb = -7.6f;
    }
    // ================================================================= CITY POP (v1.1, appended)
    {   // 24. fretless-style mono bass: soft finger attack, a "mwah" that blooms after the onset
        //     (dark start, DCW peak ~120 ms later, slow settle), slides on overlapping notes
        PatchDef& d = add("Fretless", "CITY POP");
        d.vmode = VMode::Legato;
        d.glideMs = 230;            // per octave, linear: a 4th slides in ~96 ms, an octave in 230 ms
        d.lines = LineMode::Dual;
        d.detune = 3;
        d.l1 = line(Saw, -12, env(0.10f, {{0.50f, 110}, {0.18f, 1600}}, 1, 150, 0.05f), env(0, {{1, 8}, {0.7f, 2500}}, 1));
        d.l1.kfW = 3;
        d.l2 = line(Reso2, -12, env(0.05f, {{0.85f, 140}, {0.45f, 1200}}, 1, 150, 0), env(0, {{1, 12}, {0.35f, 1800}}, 1), 0.65f);
        d.relMs = 110;
        d.velAmp = 0.4f; d.velDcw = 0.3f;
        d.lfoHz = 5.0f; d.lfoDelayMs = 450; d.lfoFadeMs = 400; d.lfoVib = 10;
        d.toneHz = 6000;
        d.chorusMix = 0.2f;
        d.revMix = 0.08f;
        d.mod.vib = 25;
        d.trimDb = -3.6f;
    }
    // ================================================================= METAL (v1.2, appended)
    {   // 25. held grind bass for drop tunings: bright sustain, hard drive, locked mono fundamental
        PatchDef& d = add("Drop Grind", "METAL");
        d.lowMono = true;
        d.vmode = VMode::Legato;
        d.lines = LineMode::Double;
        d.detune = 6;
        d.l1 = line(Saw, -12, env(0.3f, {{1.0f, 1}, {0.75f, 260}}, 1, 90, 0), env(0, {{1, 1}, {0.88f, 500}}, 1));
        d.relMs = 45;
        d.velAmp = 0.5f; d.velDcw = 0.35f;
        d.driveDb = 16; d.toneHz = 11000;
        d.mod.lfoDcw = 0.35f; d.lfoHz = 6.0f;
        d.bite = 0.45f;
        finish(d);
    }
    {   // 26. palm-mute style stab: every hit restarts, gone in ~150 ms
        PatchDef& d = add("Mute Stab", "METAL");
        d.lowMono = true;
        d.vmode = VMode::Mono;
        d.lines = LineMode::Dual;
        d.l1 = line(Saw, -12, env(1.0f, {{0.70f, 70}, {0.25f, 170}}), env(0, {{1, 0.5f}, {0.62f, 60}, {0, 170}}));
        d.l2 = line(Pulse, 0, env(1.0f, {{0.55f, 60}}), env(0, {{0.8f, 0.5f}, {0, 110}}), 0.6f);
        d.relMs = 25;
        d.velAmp = 0.5f; d.velDcw = 0.35f;
        d.driveDb = 16; d.toneHz = 12000;
        d.mod.dcw = 0.4f;
    }
    {   // 27. wiry resonant bass: the formant snarls through BITE, the low end stays clean
        PatchDef& d = add("Wire Bass", "METAL");
        d.lowMono = true;
        d.vmode = VMode::Legato;
        d.glideMs = 35;
        d.lines = LineMode::Dual;
        d.l1 = line(Reso1, -12, env(1.0f, {{0.90f, 110}, {0.74f, 900}}, 1, 90, 0.2f), env(0, {{1, 1}, {0.8f, 700}}, 1), 0.8f);
        d.l1.kfW = 3;
        d.l2 = line(SawPulse, -12, env(1.0f, {{0.70f, 200}}, 0, 90, 0.2f), env(0, {{1, 1}, {0.85f, 700}}, 1), 0.7f);
        d.relMs = 55;
        d.velAmp = 0.35f; d.velDcw = 0.3f;
        d.driveDb = 9; d.toneHz = 11000;
        d.lfoHz = 3.2f;
        d.mod.lfoDcw = 0.3f;
        d.bite = 0.6f;
    }
    {   // 28. resonant laser lead over a saw, glide, dotted echo
        PatchDef& d = add("Laser Lead", "METAL");
        d.vmode = VMode::Legato;
        d.glideMs = 60;
        d.lines = LineMode::Dual;
        d.detune = 8;
        d.l1 = line(Reso1, 0, env(0.98f, {{0.55f, 220}, {0.72f, 1400}}, 1), env(0, {{1, 2}, {0.92f, 300}}, 1));
        d.l1.kfW = 4;
        d.l2 = line(Saw, 0, flat(0.9f), env(0, {{1, 2}, {0.92f, 300}}, 1), 0.7f);
        d.relMs = 160;
        d.lfoHz = 5.8f; d.lfoDelayMs = 350; d.lfoFadeMs = 250; d.lfoVib = 14;
        d.driveDb = 6; d.toneHz = 12000;
        d.chorusMix = 0.2f;
        d.delayBeats = 0.75f; d.delayMix = 0.2f; d.delayFb = 0.35f;
        d.revMix = 0.12f;
        d.mod.vib = 25; d.mod.lfoDcw = 0.1f;
    }
    {   // 29. overdriven combo organ an octave down for doom beds
        PatchDef& d = add("Doom Organ", "METAL");
        d.lines = LineMode::Dual;
        d.l1 = line(Organ, -12, flat(0.9f), env(0, {{1, 6}}, 0));
        d.l2 = line(SawPulse, 0, env(0.9f, {{0.5f, 500}}, 0), env(0, {{1, 6}}, 0), 0.4f);
        d.relMs = 220;
        d.velAmp = 0.1f; d.velDcw = 0;
        d.lfoHz = 6.0f; d.lfoVib = 5; d.lfoFadeMs = 300;
        d.driveDb = 12; d.toneHz = 9000;
        d.chorusMode = ChorusMode::Ensemble; d.chorusMix = 0.35f;
        d.revMix = 0.22f; d.revRt = 3.2f;
        d.mod.trem = 0.35f; d.mod.vib = 8;
    }
    {   // 30. a choir that keeps changing its vowel, without the sub line of Dark Choir
        PatchDef& d = add("Ghost Choir", "METAL");
        d.lines = LineMode::Dual;
        d.l1 = line(Choir, 0, env(0.45f, {{0.95f, 1400}}, 0, 1500, 0.4f), env(0, {{1, 420}}, 0));
        d.l2 = line(Choir, 12, flat(0.7f), env(0, {{1, 1300}}, 0), 0.22f);
        d.relMs = 1900;
        d.velAmp = 0.4f; d.velDcw = 0.15f;
        d.lfoHz = 0.16f; d.lfoVowel = 0.55f; d.lfoVib = 4; d.lfoRand = true;
        d.chorusMode = ChorusMode::Ensemble; d.chorusMix = 0.5f;
        d.revMix = 0.36f; d.revRt = 4.5f;
        d.mod.l2Level = 0.6f; d.mod.dcw = 0.2f;
    }
    // ================================================================= NEON (v1.2, appended)
    {   // 31. bright wide digital strings that cut
        PatchDef& d = add("Neon Strings", "NEON");
        d.lines = LineMode::Dual;
        d.detune = 14;
        const EnvDef dcw = env(0.5f, {{0.92f, 500}}, 0, 800, 0.4f), dca = env(0, {{1, 220}}, 0);
        d.l1 = line(Saw, 0, dcw, dca);
        d.l2 = line(Saw, 12, dcw, dca, 0.55f);
        d.relMs = 1100;
        d.lfoHz = 5.0f; d.lfoDelayMs = 600; d.lfoFadeMs = 500; d.lfoVib = 6;
        d.chorusMode = ChorusMode::Ensemble; d.chorusMix = 0.65f;
        d.revMix = 0.25f; d.revRt = 3.0f;
        d.mod.dcw = 0.2f; d.mod.dcwL2 = 0.2f; d.mod.vib = 15;
    }
    {   // 32. big power-ballad brass: sforzando scoop, bright sustain
        PatchDef& d = add("Arena Brass", "NEON");
        d.lines = LineMode::Dual;
        d.detune = 11;
        const EnvDef dcw = env(0.2f, {{0.98f, 45}, {0.84f, 420}}, 1, 180, 0.15f), dca = env(0, {{1, 12}, {0.88f, 400}}, 1);
        d.l1 = line(Saw, 0, dcw, dca);
        d.l2 = line(SawPulse, 0, dcw, dca, 0.8f);
        d.relMs = 180;
        d.pitchEnvSt = -0.6f; d.pitchEnvMs = 45;
        d.velAmp = 0.45f; d.velDcw = 0.25f;
        d.driveDb = 2;
        d.chorusMix = 0.45f;
        d.revMix = 0.22f; d.revRt = 2.2f;
        d.lfoHz = 5.2f; d.lfoDelayMs = 700; d.lfoFadeMs = 400; d.lfoVib = 6;
        d.mod.vib = 20;
    }
    {   // 33. crunchy arcade arp with a dotted echo
        PatchDef& d = add("Arcade Arp", "NEON");
        d.lines = LineMode::Double;
        d.detune = 7;
        d.l1 = line(Pulse, 0, env(0.60f, {{0.26f, 140}}), env(0, {{1, 0.5f}, {0.55f, 90}, {0, 460}}));
        d.relMs = 140;
        d.velAmp = 0.45f; d.velDcw = 0.2f;
        d.driveDb = 8;              // rounds off the needle peaks of the narrow pulse
        d.crunch = 0.8f; d.toneHz = 9000;
        d.delayBeats = 0.75f; d.delayMix = 0.26f; d.delayFb = 0.42f;
        d.revMix = 0.1f;
        d.mod.dcw = 0.3f;
        finish(d);
    }
    {   // 34. glassy digital raindrops: ring bell over a soft sine body
        PatchDef& d = add("Glass Rain", "NEON");
        d.lines = LineMode::Ring;
        d.ringMix = 0.45f;
        d.l1 = line(DSine, 12, env(0.5f, {{0.1f, 500}}), env(0, {{1, 0.5f}, {0, 3600}}));
        d.l1.kfA = 5;
        d.l2 = line(Square, 24 + 7.02f, flat(0.35f), env(0, {{1, 0.5f}, {0.2f, 900}}));
        d.relMs = 1400;
        d.velAmp = 0.55f; d.velDcw = 0.25f;
        d.chorusMix = 0.35f;
        d.delayBeats = 0.5f; d.delayMix = 0.2f; d.delayFb = 0.45f;
        d.revMix = 0.38f; d.revRt = 4.0f;
        d.mod.trem = 0.3f;
    }
    // ================================================================= POCKET (v1.2, appended)
    {   // 35. calculator melody through its own little speaker
        PatchDef& d = add("Pocket Tune", "POCKET");
        d.lines = LineMode::Dual;
        d.l1 = line(Square, 0, env(0.95f, {{0.35f, 160}}), env(0, {{1, 0.5f}, {0.55f, 120}, {0.35f, 1500}}, 2));
        d.l2 = line(Pulse, 12, flat(0.6f), env(0, {{0.6f, 0.5f}, {0, 90}}), 0.7f);
        d.relMs = 90;
        d.velAmp = 0.3f; d.velDcw = 0.2f;
        d.lfoHz = 6.4f; d.lfoDelayMs = 180; d.lfoFadeMs = 120; d.lfoVib = 14;
        d.crunch = 0.75f; d.toneHz = 9000;
        d.revMix = 0.10f; d.revRt = 0.9f;
        d.mod.trem = 0.4f;
        d.speaker = 0.7f;
    }
    {   // 36. organ chords on a keyboard whose batteries give up: slow sag, flutter, tired speaker
        PatchDef& d = add("Dead Battery", "POCKET");
        d.lines = LineMode::Dual;
        d.detune = 16;
        d.l1 = line(Organ, 0, env(0.9f, {{0.35f, 2600}}), env(0, {{1, 8}, {0.72f, 2400}}, 1));
        d.l2 = line(Square, 0, env(0.55f, {{0.2f, 2600}}), env(0, {{1, 8}, {0.72f, 2400}}, 1), 0.5f);
        d.relMs = 260;
        d.velAmp = 0.2f; d.velDcw = 0.1f;
        d.pitchEnvSt = 0.35f; d.pitchEnvMs = 2200;
        d.lfoHz = 0.7f; d.lfoVib = 16; d.lfoRand = true;
        d.crunch = 0.9f; d.toneHz = 6000;
        d.chorusMix = 0.3f;
        d.revMix = 0.14f; d.revRt = 1.3f;
        d.mod.vib = 45;
        d.speaker = 0.45f;
    }
    // ---- RESPONSE = FULL: level (LUFS over a phrase in the patch's range) and BRIGHT correction
    levels(*this);
}

const Table& table() { static const Table t; return t; }

} // namespace

int numPatches() { return table().n; }
const PatchDef& patch(int i) {
    const Table& t = table();
    return t.p[i < 0 ? 0 : (i >= t.n ? t.n - 1 : i)];
}

} // namespace pk
