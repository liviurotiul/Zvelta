// The devices: table, voicings and the frequency responses that follow from it.
#include "patina_dsp.h"
#include <algorithm>
#include <initializer_list>

namespace pat {

namespace {
// table. Field order: see struct Device.
#define NOB {0, 0, 0}
#define NOC {0, 0, 0, 0}
#define NOM {0, 0}
// the v1.1 fields, all off
#define NEW , {}, 0, 0, 0, 0, 0, 0, 0, {0, 0}, 0, 0, 0, 0, 0
const Device kV10[kNumV10Devices] = {
    // 0 Cassette
    {"Cassette", "CASSETTE", CatTape,
     "A good home deck on normal tape: soft top, gentle wobble, a little hiss. The default.",
     0.f, 0.f, 25, 2, 11000, 2, {80, 2.0f, 0.9f}, NOB, SatTape, 4, 8, NOC, NOC, 0, 0, 0, 0, 0, false,
     {0.15f, 0.6f}, {0.08f, 0.25f}, {0.04f, 9}, 0.5f, -4, 20, 0, 2, 0,
     HissTape, -62, 0, 0, 0, 0, 0, 0, 0, 0.0f, 0.75f NEW},
    // 1 Pocket Player
    {"Pocket Player", "POCKET", CatTape,
     "A worn 80s portable: wobbly, narrow, hissy, with a pumping top end.",
     0.35f, 0.f, 40, 2, 8000, 2, {100, 2.5f, 0.8f}, NOB, SatTape, 6, 9, NOC, {-30, 2.5f, 3, 120}, 0, 0, 0, 0, 0, false,
     {0.35f, 0.9f}, {0.25f, 0.2f}, {0.10f, 11}, 2, -6, 35, 0, 2, 0,
     HissTape, -56, 0, 0, 0, 0, 0, 0, 0, 0.0f, 0.8f NEW},
    // 2 Car Cassette
    {"Car Cassette", "CAR DECK", CatTape,
     "Side B in a car deck: dull top from the reverse-side azimuth, cabin bass, forward door speakers.",
     0.30f, 0.f, 45, 2, 9000, 2, {70, 5.0f, 0.7f}, {2200, 3.0f, 1.2f}, SatTape, 4, 8, NOC, NOC, 0, 0, 0, 0, 0, false,
     {0.25f, 1.1f}, {0.12f, 0.3f}, {0.06f, 10}, 1, -5, 45, 0, 2, 0,
     HissTape, -60, 0, 0, 0, 0, 0, 0, 0, 0.0f, 0.8f NEW},
    // 3 Stretched Tape
    {"Stretched Tape", "STRETCH", CatTape,
     "A warped, dying tape: seasick wow, dropouts, smeared stereo.",
     0.15f, 0.f, 60, 2, 6000, 2, {120, 2.0f, 0.8f}, NOB, SatTape, 7, 10, NOC, NOC, 0, 0, 0, 0, 0, false,
     {1.2f, 0.4f}, {0.5f, 0.15f}, {0.15f, 7}, 8, -14, 60, 0, 2, 0,
     HissTape, -54, 0, 0, 0, 0, 0, 0, 0, 0.0f, 0.9f NEW},
    // 4 Video Tape
    {"Video Tape", "VIDEO", CatTape,
     "Audio from an old video tape: thin bass, more hiss, fast flutter and a hint of 60 Hz buzz.",
     0.50f, 0.f, 100, 2, 10000, 4, NOB, NOB, SatTape, 3, 4, NOC, NOC, 0, 0, 0, 0, 0, false,
     {0.08f, 0.5f}, {0.05f, 0.2f}, {0.12f, 14}, 0.5f, -6, 15, 0, 2, 0,
     HissTape, -54, 0, 0, 0, 0, 0, -62, 0, 0.0f, 0.8f NEW},
    // 5 Memo Recorder
    {"Memo Recorder", "MEMO", CatTape,
     "A pocket dictation recorder: mono, narrow band, breathing auto-gain.",
     1.f, 0.f, 300, 4, 4000, 4, {1500, 3.0f, 1.0f}, NOB, SatSpeaker, 6, 0, {-34, 6, 5, 400}, NOC, 0, 0, 0, 0, 0, false,
     {0.4f, 1.3f}, {0.3f, 0.3f}, {0.2f, 12}, 1, -6, 0, 0, 2, 0,
     HissFlat, -50, 0, 0, 0, 0, 0, 0, 0, 0.0f, 0.9f NEW},
    // 6 Vinyl
    {"Vinyl", "VINYL", CatDisc,
     "An LP: slow off-centre wobble, light crackle and pops, mono bass.",
     0.f, 150.f, 20, 2, 16000, 2, NOB, NOB, SatTape, 2, 0, NOC, NOC, 0, 0, 0, 0, 0, false,
     {0.08f, 0.5556f}, NOM, NOM, 0, 0, 0, 0, 2, 0,
     HissTape, -72, 6, -40, 0.2f, -26, -62, 0, 0, 0.0f, 0.75f NEW},
    // 7 Shellac 78
    {"Shellac 78", "SHELLAC", CatDisc,
     "A 78 on a horn gramophone: honky mids, dense crackle, mono.",
     1.f, 0.f, 250, 2, 5000, 4, {1200, 4.0f, 1.5f}, {2800, 3.0f, 2.0f}, SatSpeaker, 4, 0, NOC, NOC, 0, 0, 0, 0, 0, false,
     {0.3f, 1.3f}, {0.1f, 0.2f}, NOM, 0, 0, 0, 0, 2, 0,
     HissSurface, -46, 25, -34, 1, -24, 0, 0, 0, -0.3f, 0.9f NEW},
    // 8 AM Radio
    {"AM Radio", "AM RADIO", CatRadio,
     "A mono AM receiver: 4.5 kHz band, heavy broadcast squash, static and fading.",
     1.f, 0.f, 100, 4, 4500, 4, {1000, 2.0f, 0.7f}, NOB, SatSpeaker, 3, 0, {-30, 8, 2, 150}, NOC, 4, 0.08f, 0, 0, 0, false,
     NOM, NOM, NOM, 0, 0, 0, 0, 2, 0,
     HissNone, 0, 0, 0, 0, 0, 0, 0, -50, 0.0f, 0.9f NEW},
    // 9 FM Radio
    {"FM Radio", "FM RADIO", CatRadio,
     "A late-night FM station: 15 kHz stereo, loud and boxed by the broadcast processor.",
     0.10f, 0.f, 30, 2, 15000, 4, NOB, NOB, SatNone, 0, 0, {-26, 3, 3, 200}, {-24, 4, 1, 60}, 0, 0, 0, 0, 0, false,
     NOM, NOM, NOM, 0, 0, 0, 0, 2, 0,
     HissFlat, -66, 0, 0, 0, 0, 0, 0, 0, 0.0f, 0.5f NEW},
    // 10 Next Room
    {"Next Room", "NEXT RM", CatRoom,
     "The band playing behind a wall: only the boom gets through.",
     0.70f, 0.f, 40, 2, 450, 4, {80, 4.0f, 1.0f}, NOB, SatTape, 3, 0, {-30, 4.0f, 4, 200}, NOC, 0, 0, 0, 0, 0, false,
     NOM, NOM, NOM, 0, 0, 0, 0, 2, -6,
     HissNone, 0, 0, 0, 0, 0, 0, 0, 0, -0.8f, 1.3f NEW},
    // 11 Phone Call
    {"Phone Call", "CALL", CatPhone,
     "Over a phone line: 300-3,400 Hz, 8 kHz, 8-bit companded.",
     1.f, 0.f, 300, 4, 3400, 4, NOB, NOB, SatSpeaker, 2, 0, {-30, 3, 5, 200}, NOC, 0, 0, 0, 8000, 8, true,
     NOM, NOM, NOM, 0, 0, 0, 3600, 4, 0,
     HissFlat, -64, 0, 0, 0, 0, 0, 0, 0, 0.0f, 0.9f NEW},
    // 12 Phone Speaker
    {"Phone Speaker", "SPEAKER", CatPhone,
     "A song played on a phone's own speaker: no bass, edgy mids, slight distortion.",
     1.f, 0.f, 450, 4, 12000, 2, {2500, 5.0f, 1.2f}, NOB, SatSpeaker, 8, 0, {-28, 4, 3, 150}, NOC, 0, 0, 0, 0, 0, false,
     NOM, NOM, NOM, 0, 0, 0, 0, 2, 0,
     HissNone, 0, 0, 0, 0, 0, 0, 0, 0, 0.0f, 0.9f NEW},
    // 13 Twelve Bit
    {"Twelve Bit", "12 BIT", CatBeat,
     "A classic 12-bit drum sampler at 26 kHz without a smoothing filter: hot, punchy, gritty aliasing.",
     0.f, 0.f, 0, 2, 0, 2, NOB, NOB, SatTape, 2, 0, NOC, NOC, 0, 0, 0, 26040, 12, false,
     NOM, NOM, NOM, 0, 0, 0, 12000, 2, 0,
     HissNone, 0, 0, 0, 0, 0, 0, 0, 0, 0.0f, 1.0f NEW},
    // 14 Dusty Loop
    {"Dusty Loop", "DUSTY", CatBeat,
     "A lo-fi beat loop: band-limited, saturated, 12-bit, a little wobble and crackle.",
     0.20f, 0.f, 150, 2, 7000, 2, NOB, NOB, SatTape, 6, 0, NOC, NOC, 0, 0, 0, 32000, 12, false,
     {0.2f, 0.5f}, {0.1f, 0.2f}, NOM, 0, 0, 0, 0, 2, 0,
     HissTape, -66, 3, -44, 0.1f, -30, 0, 0, 0, 0.0f, 0.8f NEW},
    // 15 Disco Pump
    {"Disco Pump", "PUMP", CatBeat,
     "Future-funk style: a bright, compressed loop pumping on every quarter note in time with the song.",
     0.f, 0.f, 30, 2, 12000, 2, {70, 3.0f, 0.8f}, NOB, SatTape, 3, 0, {-24, 3, 10, 150}, NOC, 0, 0, 10, 0, 0, false,
     NOM, NOM, NOM, 0, 0, 0, 0, 2, 0,
     HissNone, 0, 0, 0, 0, 0, 0, 0, 0, 0.0f, 1.0f NEW},
};
#undef NOB
#undef NOC
#undef NOM
#undef NEW



// ------------------------------------------------------------------ devices added in v1.1
constexpr int kHandheld = 16, kArena = 17;
// Device steps of the two added devices: on the border of Dusty Loop | Disco Pump and of Next Room | Phone Call, and
// between two MIDI CC values and two whole percents, so a value somebody fixed in v1.0 never meets them
constexpr int kStepHandheld = 188, kStepArena = 136;

struct Rows {
    Device r[kNumRows] = {};
    static void body(Device& d, std::initializer_list<Bell> b) {
        int n = 0;
        for (const Bell& x : b) if (n < kMaxBody) d.body[n++] = x;
    }
    Rows() {
        for (int i = 0; i < kNumV10Devices; ++i) r[i] = kV10[i];
        // v1.0 rounded the clock to host samples; that jitter is most of the grit of the two samplers and was a different one
        // at every sample rate. Now it is that of a 48 kHz session everywhere (there the phone's 8 kHz clock is exact).
        r[11].clockHz = r[13].clockHz = r[14].clockHz = 48000;

        // A 4-bit sample channel at 11 kHz through a thumb-sized speaker. The step size follows the level (companded),
        // so the grit stays in proportion and quiet notes do not fall into silence.
        Device& g = r[kHandheld];
        g.name = "Handheld Game"; g.shortName = "HANDHELD"; g.cat = CatBeat;
        g.desc = "A 4-bit sample channel in a pocket game console: crunchy steps, ringing aliases, tiny speaker.";
        g.mono = 1.f;
        g.hp = 180; g.hpOrd = 2; g.lpOrd = 2;
        g.sat = SatSpeaker; g.drive = 4;
        g.comp = {-28, 3, 4, 120};
        g.rate = 11025; g.bits = 4; g.mulaw = true;
        g.postLp = 7500; g.postOrd = 2;
        body(g, {{620, 3.5f, 2.5f}, {1450, -3.0f, 3.0f}, {2700, 4.0f, 3.5f}, {4600, 3.0f, 5.0f}});
        g.k = 0.9f;
        g.ceilDb = 0.9f; // steps and speaker peaks reach about 1 dB higher between the samples

        // The PA of a big empty hall heard from the last row: air takes the top, the far walls answer late.
        Device& h = r[kArena];
        h.name = "Empty Arena"; h.shortName = "ARENA"; h.cat = CatRoom;
        h.desc = "The soundcheck in an empty arena, heard from the last row: far away, wide, with late echoes off the walls.";
        h.mono = 0.5f;
        h.hp = 55; h.hpOrd = 2; h.lp = 5200; h.lpOrd = 2; h.postOrd = 2;
        h.p1 = {130, 2.5f, 0.8f}; h.p2 = {2300, 2.0f, 1.0f};
        h.sat = SatTape; h.drive = 3;
        h.roomDb = 2.0f;
        h.trim = -0.7f; // the echoes fill the gaps, which the loudness match does not count
        h.slapMs[0] = 118; h.slapMs[1] = 173; h.slapDb = -7;
        h.hallSec = 2.8f; h.hallPre = 0.032f;
        h.k = 0.9f;

        // ---- voicing 1: the same devices with the box, the horn, the turning record and the air around them
        for (int i = 0; i < kNumDevices; ++i) r[kNumDevices + i] = r[i];
        Device* d = r + kNumDevices;
        // tape: modulation noise ("grain") that comes and goes with the sound, a wow that wanders, the head bump's dip
        d[0].grainDb = -42; d[0].wowJit = 1; body(d[0], {{48, 1.5f, 1.0f}, {165, -1.5f, 0.9f}});
        d[1].grainDb = -34; d[1].wowJit = 1; body(d[1], {{850, -2.5f, 0.8f}, {3100, 3.5f, 2.2f}, {5400, 3.0f, 4.0f}});
        d[2].grainDb = -40; d[2].wowJit = 1;
        body(d[2], {{92, 2.5f, 3.5f}, {165, -3.5f, 2.5f}, {410, 3.0f, 3.5f}, {1050, -3.0f, 2.5f}, {2700, 3.5f, 3.0f}});
        d[3].grainDb = -31; d[3].wowJit = 1;
        d[4].grainDb = -36; d[4].wowJit = 1; d[4].dropRate = 3; d[4].dropDb = -9;
        body(d[4], {{330, 2.5f, 1.0f}, {1200, -2.5f, 1.0f}, {3600, 4.0f, 1.6f}});
        d[5].grainDb = -34; d[5].wowJit = 1;
        body(d[5], {{780, 4.0f, 6.0f}, {1250, -3.5f, 5.0f}, {1900, 5.0f, 7.0f}, {3300, 5.0f, 8.0f}});
        // records: half of the clicks sit in the groove and come round again; a horn is a row of resonances
        d[6].revPart = 0.5f; d[6].lp = 12500; d[6].drive = 5; d[6].emph = 4; d[6].wow.pct = 0.16f;
        d[6].hissDb = -64; d[6].crackleRate = 10; d[6].crackleDb = -34; d[6].popRate = 0.33f; d[6].popDb = -22;
        body(d[6], {{190, 2.0f, 0.7f}, {3300, -2.5f, 0.7f}});
        d[7].revPart = 0.5f;
        body(d[7], {{420, 5.0f, 6.0f}, {780, -3.5f, 4.0f}, {1250, 4.0f, 7.0f}, {1900, -3.0f, 5.0f}, {2700, 5.0f, 7.0f}});
        // radio on the air: AM fades selectively and whistles, FM narrows when the signal gets weak
        d[8].notchDb = -9; d[8].whistleDb = -57; d[8].trim += 0.7f; // (the fades take more than their middle)
        body(d[8], {{185, 4.0f, 3.0f}, {560, -3.0f, 2.5f}, {1400, 3.0f, 4.0f}, {2600, 3.5f, 5.0f}});
        d[9].sideFade = 0.5f; d[9].ceilDb = 1.6f; body(d[9], {{85, 1.0f, 0.8f}, {420, -2.5f, 0.7f}, {4500, 3.5f, 0.8f}});
        // the wall's room modes, and the gap under the door that makes the song recognisable
        d[10].leakDb = -20; body(d[10], {{52, 3.0f, 4.0f}, {95, 3.5f, 4.0f}, {190, 2.5f, 4.0f}});
        d[11].mono = 1.f; body(d[11], {{900, 3.0f, 2.5f}, {1500, -2.0f, 2.5f}, {2500, 4.0f, 3.0f}});
        d[12].postLp = 9000;
        body(d[12], {{780, 4.0f, 5.0f}, {1150, -3.5f, 6.0f}, {1900, 4.0f, 5.0f}, {3400, -3.5f, 6.0f}, {5200, 5.0f, 6.0f}, {7600, 3.0f, 6.0f}});
        // samplers: hotter into the converter, but the hits keep their punch
        d[13].drive = 4.5f; d[13].postLp = 11000; body(d[13], {{115, 1.5f, 0.9f}, {2300, 3.0f, 0.8f}});
        d[14].revPart = 0.5f; d[14].grainDb = -42; d[14].wowJit = 1; body(d[14], {{260, 2.0f, 1.0f}, {3800, 2.0f, 1.5f}});
        d[15].ceilDb = 1.3f; body(d[15], {{420, -2.0f, 0.8f}, {6500, 3.0f, 0.8f}});
        // MIX: the narrow devices did a tenth of their work in the first quarter of the travel; now it is about a fifth
        d[4].k = 0.55f; d[5].k = 0.68f; d[7].k = 0.6f; d[8].k = 0.55f; d[10].k = 1.5f; d[11].k = 0.75f; d[12].k = 0.65f; d[14].k = 0.6f;
        d[16].k = 0.6f; d[17].k = 0.7f;
    }
};
const Rows kRows;

inline double butterMag2(double u, int ord) { // |H|^2 of a Butterworth LP at normalised frequency u
    const double u2 = u * u;
    return 1.0 / (1.0 + (ord >= 4 ? u2 * u2 * u2 * u2 : u2 * u2));
}
inline double bellMag2(double f, const Bell& b, double db) {
    if (b.f <= 0 || db == 0) return 1.0;
    const double A = std::pow(10.0, db / 40.0), u = f / b.f, q = b.q;
    const double re = 1.0 - u * u;
    return (re * re + (u * A / q) * (u * A / q)) / (re * re + (u / (A * q)) * (u / (A * q)));
}
} // namespace

float deviceValue(int d) {
    d = std::clamp(d, 0, kNumDevices - 1);
    const int step = d == kHandheld ? kStepHandheld : d == kArena ? kStepArena : d * (kDeviceSteps / (kNumV10Devices - 1));
    return (float)step / (float)kDeviceSteps;
}

int deviceIndex(float v) {
    v = v > 0.f ? (v < 1.f ? v : 1.f) : 0.f; // NaN -> 0
    const int step = (int)(v * (float)kDeviceSteps + 0.5f);
    if (step == kStepHandheld) return kHandheld;
    if (step == kStepArena) return kArena;
    return (int)(v * (float)(kNumV10Devices - 1) + 0.5f); // everything else as in v1.0
}

const char* catName(int c) {
    static const char* const n[kNumCats] = {"TAPE", "DISC", "RADIO", "ROOM", "PHONE", "BEAT"};
    return c >= 0 && c < kNumCats ? n[c] : "";
}

const Device& row(int r) { return kRows.r[std::clamp(r, 0, kNumRows - 1)]; }
const Device& device(int i, int voicing) {
    return row(std::clamp(voicing, 0, kNumVoicings - 1) * kNumDevices + std::clamp(i, 0, kNumDevices - 1));
}

EqAt eqAt(const Device& d, double a, double fs) {
    a = std::clamp(a, 0.0, 1.0);
    const double Fmax = std::min(22000.0, 0.45 * fs);
    const double ak = std::pow(a, (double)d.k);
    EqAt e{};
    e.hp = d.hp > 0 ? 10.0 * std::pow(d.hp / 10.0, ak) : 0.0;
    e.lp = d.lp > 0 ? Fmax * std::pow(std::min((double)d.lp, Fmax) / Fmax, ak) : 0.0;
    e.post = d.postLp > 0 ? Fmax * std::pow(std::min((double)d.postLp, Fmax) / Fmax, ak) : 0.0;
    e.p1db = a * d.p1.db;
    e.p2db = a * d.p2.db;
    e.a = a;
    return e;
}

double bandDb(const Device& d, const EqAt& e, double f) {
    double m2 = 1.0;
    if (e.hp > 0) m2 *= butterMag2(e.hp / f, d.hpOrd);
    if (e.lp > 0) m2 *= butterMag2(f / e.lp, d.lpOrd);
    if (e.post > 0) m2 *= butterMag2(f / e.post, d.postOrd);
    m2 *= bellMag2(f, d.p1, e.p1db);
    m2 *= bellMag2(f, d.p2, e.p2db);
    for (const Bell& b : d.body) m2 *= bellMag2(f, b, e.a * b.db);
    return 10.0 * std::log10(m2 + 1e-30);
}

double wowPeakPct(const Device& d) { return d.wow.pct + d.drift.pct + d.flutter.pct; }

} // namespace pat
