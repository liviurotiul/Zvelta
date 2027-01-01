// Hellforge factory patches: the v2 set and the second bank of 2.1. Engine settings
// are fixed here; the macro knobs tweak them. inTrimDb comes from the shaper-input calibration
// (one note at velocity 100 peaks at -12 dBFS into the lanes) and trimDb from the output level
// calibration (-14 dBFS short-term RMS at default knobs); both are measured by the test.
#include "hellforge_patches.h"
#include <cstring>
#include <string>
#include <vector>

namespace hf {
namespace {

enum { SH_SINE = 0, SH_TRI = 1, SH_SAWUP = 2, SH_SAWDN = 3, SH_SQR = 4, SH_SH = 5, SH_SMOOTH = 6 };
enum { D_TONE, D_DRIVE, D_GRIT, D_MOTION, D_SUB, D_ATTACK, D_RELEASE, D_CHOP, D_SPACE, D_VOLUME };

uint16_t pat(const char* s, char on = 'x') {
    uint16_t m = 0;
    for (int i = 0; i < 16 && s[i]; ++i)
        if (s[i] == on) m = (uint16_t)(m | (1u << i));
    return m;
}
void seq(float* dst, std::initializer_list<float> v) { int i = 0; for (float x : v) if (i < 16) dst[i++] = x; }
void extras(Patch& p, float dbl, float punch, int cab) { p.defX[0] = dbl; p.defX[1] = punch; p.defX[2] = (float)cab / 6.0f; }
enum { C_PATCH, C_OFF, C_MODERN, C_DARK, C_OPEN, C_BASS, C_RADIO };   // cabinets (CabType)
float chopDef(int idx) { return (float)idx / 7.0f; }   // 1 1/4, 2 1/8, 3 1/8T, 4 1/16, 5 1/16T, 6 1/32, 7 1/64

OscP osc(uint8_t algo, float semis = 0, float cents = 0, float db = 0) {
    OscP o;
    o.algo = algo; o.semis = semis; o.cents = cents; o.db = db;
    return o;
}
OscP pulsr(float ms, float semis = 0, float cents = 0, float db = 0) { OscP o = osc(OSC_PULSR, semis, cents, db); o.pulsrMs = ms; return o; }
NoiseP noise(uint8_t type, float db) { NoiseP n; n.type = type; n.db = db; return n; }

// RIFF BASE: mono retrig on the guitar's own notes, first pedal (PRE 18 dB) before the
// pre-HPF, mid hump, cab + post-HPF, PRE comp, velocity into drive and the lane blend
Patch riffBase() {
    Patch p;
    p.cat = "RIFF";
    p.vmode = VM_MONO; p.voices = 1; p.pbRange = 2; p.randomPhase = false;
    p.preDb = 18;
    p.aenv = {0.0005f, 0.3f, 1.0f, 0.045f};
    p.hpf = 170; p.humpDb = 6; p.humpHz = 900;
    p.cab = true; p.postHpf = 200;
    p.comp = 0.8f;
    p.lowShelfDb = 0; p.dipDb = 3; p.shelfDb = 4;
    p.velAmp = 0.4f; p.velDrive = 6; p.velBlend = 0.35f;
    p.spring = 0.06f;
    return p;
}
// LEAD share: mono legato with glide, wide bend, dotted-1/8 tape echo, plate, MW vibrato
Patch leadBase() {
    Patch p;
    p.cat = "LEAD";
    p.vmode = VM_LEGATO; p.voices = 1; p.glideMs = 40; p.pbRange = 12; p.randomPhase = true;
    p.hpf = 250; p.postHpf = 150;
    p.echoBeats = 0.75f; p.echoFb = 0.35f; p.echoMix = 0.15f; p.echoSatDb = 12;
    p.plate = 0.10f; p.rt60 = 2.2f;
    p.comp = 0.7f;
    p.lfoShape = SH_SINE; p.lfoHz = 5.5f; p.mw.vibCents = 40;
    p.echoPing = true;
    p.velAmp = 0.3f; p.velDrive = 4;
    return p;
}

std::vector<Patch> build() {
    std::vector<Patch> v;
    Patch p;

    // ================================================================ RIFF LAYERS
    // 1. FORGE RIFF: chains 1 + 2 recombined, crushed first, motorised pedal every 16th
    p = riffBase();
    p.name = "FORGE RIFF"; p.tag = "CRUSHED PEDAL RIFF, 16TH MOVES";
    p.o1 = osc(OSC_SINE); p.o2 = pulsr(0.6f, 0, 0, -6);
    p.nz[0] = noise(NZ_RING, -14);
    p.flt = FLT_LP12; p.snarl = SN_HARD; p.fc = 3500; p.res = 0.3f; p.key = 0.5f; p.envOct = 1;
    p.fenv = {0.0005f, 0.08f, 0.4f, 0.06f};
    p.crushPre = true; p.crushBits = 10; p.crushKey = 24; p.crushMix = 0.35f; p.rotTable = 3; p.rotMix = 0.3f;
    p.fuzzDb = 38; p.tubeDb = 26; p.phOn = true; p.phBeats = 1; p.phDepth = 0.5f; p.phFb = 0.6f;
    p.blend = 0.55f;
    p.fbr = FBR_HOWL; p.howlH = 3; p.howlGmax = 1.15f; p.howlDb = -16;
    p.pmShape = SHP_SEQ; p.pmBeats = 0.25f; p.pmDriveDb = 6; p.pmPhOct = 1;
    seq(p.pmSeq, {0, 1, -0.5f, 0.5f, 0, 1, -1, 0.5f, 0, 1, -0.5f, 1, -1, 0.5f, 0, -0.5f});
    p.mw.crushMix = 0.5f; p.mw.rotTo = 7;
    p.inTrimDb = 0; p.trimDb = 0;
    v.push_back(p);

    // 2. TAPE CHUG: octave-fuzz unison chug into a saturated, wobbling tape slap
    p = riffBase();
    p.name = "TAPE CHUG"; p.tag = "OCTAVE FUZZ + HOT TAPE SLAP";
    p.o1 = osc(OSC_SINE); p.o2 = osc(OSC_PULSE, 0, 7, -4); p.o2.pw = 0.35f;
    p.flt = FLT_LP24; p.fc = 2200; p.res = 0.2f; p.key = 0.4f; p.envOct = 1.5f;
    p.fenv = {0.0005f, 0.1f, 0.35f, 0.05f};
    p.laneA = LA_RECT; p.rectOct = 0.8f; p.fuzzDb = 34; p.tubeDb = 28; p.blend = 0.65f;
    p.echoBeats = 0.0625f; p.echoFb = 0; p.echoMix = 0.25f; p.echoSatDb = 18; p.echoWow = 3;
    p.mw.octMixTo = 1.0f; p.mw.wowMul = 2;
    v.push_back(p);

    // 3. NINE STRING: djent doubler, pick-click snap, asymmetric bite, note-locked comb edge
    p = riffBase();
    p.name = "NINE STRING"; p.tag = "DJENT DOUBLER, METAL COMB EDGE";
    p.o1 = pulsr(0.35f); p.o2 = osc(OSC_SAW, 12, 0, -8); p.o2.uni = 2; p.o2.uniCents = 8; p.o2.spread = 0.3f;
    p.flt = FLT_LP24; p.fc = 1600; p.res = 0.25f; p.key = 0.5f; p.envOct = 2.5f;
    p.fenv = {0.0005f, 0.045f, 0.15f, 0.03f};
    p.aenv = {0.0005f, 0.12f, 0.5f, 0.025f};
    p.humpDb = 8; p.humpHz = 1100;
    p.laneA = LA_ASYM; p.asymR = 0.3f; p.asymK = 1.2f; p.fuzzDb = 36; p.tubeDb = 24; p.blend = 0.6f;
    p.fbr = FBR_COMB; p.fbrRatio = 1; p.fbrFb = 0.45f; p.fbrDampHz = 5000; p.fbrMix = 0.25f;
    p.chopPattern = pat("x.x.xx.x.xx.x.x."); p.chopOwn = true;
    p.mw.envOct = 1.5f; p.mw.res = 0.25f;   // (the design's shorter snap cancelled the extra octave)
    v.push_back(p);

    // 4. SAWBLADE: 21-saw wall with motor flutter, 42 dB of fuzz
    p = riffBase();
    p.name = "SAWBLADE"; p.tag = "21-SAW WALL, MOTOR FLUTTER";
    p.o1 = osc(OSC_SAW); p.o1.uni = 7; p.o1.uniCents = 22; p.o1.spread = 0.5f;
    p.o2 = osc(OSC_SAW, -12, 0, -5); p.o2.uni = 3; p.o2.uniCents = 12; p.o2.spread = 0.3f;
    p.nz[0] = noise(NZ_HUM, -10);
    p.preDb = 12;
    p.lfoShape = SH_SQR; p.lfoHz = 31; p.lfoAmp = 0.35f; p.lfoVelRate = true;
    p.flt = FLT_LP12; p.snarl = SN_HARD; p.fc = 2800; p.res = 0.5f; p.key = 0.3f;
    p.hpf = 150;
    p.fuzzDb = 42; p.crushBits = 8; p.crushHz = 11000; p.crushMix = 0.4f;
    p.tubeDb = 30; p.phOn = true; p.phBeats = 0.5f; p.phDepth = 0.4f;
    p.blend = 0.7f;
    p.pmShape = SH_SMOOTH; p.pmBeats = 0.25f; p.pmDriveDb = 5;
    p.mw.lfoRateMul = 55.0f / 31.0f; p.mw.cutOct = 1;
    v.push_back(p);

    // 5. STARVED: fuzz at the front, starved-transistor sputter in the decay
    p = riffBase();
    p.name = "STARVED"; p.tag = "STARVED FUZZ, SPUTTERING DECAY";
    p.o1 = osc(OSC_SINE); p.o2 = osc(OSC_SINE, 12, 0, -6);
    p.nz[0] = noise(NZ_GATED, -12); p.nz[0].rateHz = 36.7f;
    p.flt = FLT_LP12; p.fc = 5000;
    p.laneA = LA_STARVE; p.starveS = 0.6f; p.fuzzDb = 36;
    p.tubeDb = 22; p.phOn = true; p.phBeats = 2; p.phDepth = 0.6f; p.phFb = 0.65f;
    p.blend = 0.75f;
    p.fbr = FBR_HOWL; p.howlH = 2; p.howlGmax = 1.1f; p.howlDb = -20;
    p.aenv.r = 0.09f;
    p.mw.starveTo = 0.95f;
    v.push_back(p);

    // 6. BITROT: chain 2 as a sound: key-tracked crusher + XOR tables, then the tube
    p = riffBase();
    p.name = "BITROT"; p.tag = "XOR-CRUSHED, THEN DRIVEN";
    p.o1 = osc(OSC_SINE); p.o2 = osc(OSC_FM2, 0, 0, -6); p.o2.ratio = 2; p.o2.index = 1.2f;
    p.flt = FLT_LP12; p.fc = 12000;
    p.crushPre = true; p.crushBits = 6; p.crushKey = 12; p.crushMix = 0.7f; p.rotTable = 9; p.rotMix = 0.6f;
    p.fuzzDb = 30; p.tubeDb = 32; p.phOn = true; p.phBeats = 1;
    p.blend = 0.5f;
    p.pmShape = SHP_SEQ; p.pmBeats = 0.5f; p.pmRot = 1; p.pmCrushOct = 1;
    seq(p.pmSeq, {0, 1, 0, 1, 1, 0, 1, 0, 0, 1, 1, 0, 1, 0, 0, 1});
    p.mw.bits = -2; p.mw.crushKeyTo = 6;
    v.push_back(p);

    // 7. MOTORPEDAL: a different pedal setting on every 16th
    p = riffBase();
    p.name = "MOTORPEDAL"; p.tag = "NEW PEDAL SETTING EVERY 16TH";
    p.o1 = osc(OSC_SINE); p.o2 = pulsr(1.0f, 0, 0, -3);
    p.flt = FLT_BP; p.fc = 1400; p.res = 0.15f; p.postLpHz = 7000;
    p.laneA = LA_FOLD; p.foldG = 6; p.fuzzDb = 30;
    p.tubeDb = 28; p.phOn = true; p.phBeats = 0.25f; p.phDepth = 0.8f; p.phFb = 0.7f;
    p.blend = 0.5f;
    p.crushBits = 9; p.crushHz = 16000; p.crushMix = 0.3f;
    p.pmShape = SHP_SEQ; p.pmBeats = 0.25f; p.pmFoldG = 3; p.pmDriveDb = 6; p.pmPhOct = 1.5f;
    seq(p.pmSeq, {1, -1, 0.5f, -0.5f, 1, 0, -1, 1, 0.5f, -1, 1, -0.5f, 0, 1, -1, 0.5f});
    p.def[D_MOTION] = 0.65f;
    p.velBlend = 0.15f;   // (the fold and tube lanes differ in level; a big velocity blend cancelled the velocity)
    p.mw.pmDivHalf = true;
    v.push_back(p);

    // 8. IRON PULSE: the pulser itself, retriggered by the waveform (skips and doubles)
    p = riffBase();
    p.name = "IRON PULSE"; p.tag = "PULSER LANE, UNPLAYED RHYTHMS";
    p.o1 = osc(OSC_SAW); p.o2 = pulsr(1.9f, 0, 7, -3);
    p.flt = FLT_LP24; p.fc = 3000; p.res = 0.2f; p.key = 0.3f;
    p.laneA = LA_PULSER; p.pulserMs = 0.8f; p.pulserMix = 0.7f; p.fuzzDb = 32;
    p.tubeDb = 30; p.blend = 0.55f; p.velBlend = 0.5f;
    p.phOn = true; p.phBeats = 0.5f; p.phDepth = 0.4f; p.phFb = 0.5f;   // (added: MOTION needs something to move)
    p.pmShape = SH_TRI; p.pmBeats = 4; p.pmDriveDb = 4;                  // (added: a slow pedal sweep per bar)
    p.fbr = FBR_COMB; p.fbrRatio = 2; p.fbrFb = -0.5f; p.fbrMix = 0.2f;
    p.mw.pulserMsTo = 0.25f;
    v.push_back(p);

    // 9. RED BASS: the 2-pole clamp filter as a riff layer: a resonant yowp on every chug
    p = riffBase();
    p.name = "RED BASS"; p.tag = "CLAMP-FILTER YOWP ON EVERY CHUG";
    p.o1 = osc(OSC_SAW); p.o2 = osc(OSC_SAW, 0, 9, -2);
    p.preDb = 12;
    p.flt = FLT_LP12; p.snarl = SN_HARD; p.fc = 650; p.res = 0.78f; p.key = 0.6f; p.envOct = 3;
    p.fenv = {0.0005f, 0.09f, 0.1f, 0.04f}; p.velFenvLo = 0.6f; p.velFenvHi = 1.2f;
    p.hpf = 150; p.humpDb = 7; p.humpHz = 1300;
    p.fuzzDb = 34; p.crushBits = 11; p.crushHz = 18000; p.crushMix = 0.2f;
    p.tubeDb = 24; p.blend = 0.6f;
    p.mw.res = 0.12f;
    v.push_back(p);

    // 10. MIC FEEDBACK: chain 4: an overloaded amp + mic, the rests fill with feedback
    p = riffBase();
    p.name = "MIC FEEDBACK"; p.tag = "RESTS SCREAM WITH AMP FEEDBACK";
    p.o1 = osc(OSC_SINE); p.o2 = osc(OSC_SINE, 19, 0, -12);
    p.flt = FLT_LP12; p.fc = 6000;
    p.fuzzDb = 40; p.tubeDb = 34; p.blend = 0.3f;
    p.fbr = FBR_HOWL; p.howlH = 4; p.howlGmax = 1.4f; p.howlDb = -4;
    p.comp = 0.9f; p.compPost = true;
    p.spring = 0.15f;
    p.aenv.r = 0.25f;
    p.mw.howlHTo = 6;
    v.push_back(p);

    // ================================================================ LEADS
    // 11. RED LEAD: hard-clamp 2-pole filter screaming at self-oscillation, then fuzzed
    p = leadBase();
    p.name = "RED LEAD"; p.tag = "CLAMP FILTER SCREAMING LEAD";
    p.o1 = osc(OSC_SAW); p.o2 = osc(OSC_PULSE, 12, 0, -6); p.o2.pw = 0.3f;
    p.flt = FLT_LP12; p.snarl = SN_HARD; p.fc = 1800; p.res = 0.88f; p.key = 1.0f; p.envOct = 2;
    p.fenv = {0.0005f, 0.22f, 0.4f, 0.2f};
    p.fuzzDb = 30; p.crushBits = 11; p.crushHz = 18000; p.crushMix = 0.2f;
    p.tubeDb = 22; p.blend = 0.6f; p.cab = true;
    p.aenv = {0.002f, 0.3f, 1.0f, 0.25f};
    p.mw.res = 0.1f;
    v.push_back(p);

    // 12. HOWL LEAD: held notes start feeding back at the octave once the attack settles
    p = leadBase();
    p.name = "HOWL LEAD"; p.tag = "FEEDBACK BLOOMS ON HELD NOTES";
    p.o1 = osc(OSC_FMFB); p.o1.fb = 1.35f; p.o1.uni = 2; p.o1.uniCents = 7; p.o1.spread = 0.3f;
    p.o2 = osc(OSC_FOLD, 12, 0, -8); p.o2.fold = 3;
    p.flt = FLT_BP; p.fc = 1800; p.res = 0.35f; p.key = 1.0f; p.postLpHz = 7000;
    p.fuzzDb = 34; p.tubeDb = 24; p.blend = 0.6f;
    p.fbr = FBR_HOWL; p.howlH = 2; p.howlGmax = 1.3f; p.howlDb = -8;
    p.comp = 0.8f; p.compPost = true;
    p.echoMix = 0.2f; p.echoFb = 0.4f; p.plate = 0.2f;
    p.aenv = {0.003f, 0.3f, 1.0f, 0.4f};
    p.lfoVib = 30;   // always-on vibrato (MOTION-scaled)
    p.mw.vibCents = 0; p.mw.howlHTo = 3; p.mw.howlG = 0.1f;
    v.push_back(p);

    // 13. RING SCREECH: inharmonic ring sidebands, rectified and fuzzed
    p = leadBase();
    p.name = "RING SCREECH"; p.tag = "ROBOT RING-MOD SCREECH";
    p.o1 = osc(OSC_SAW); p.o2 = osc(OSC_SINE, 6, 37, 0);
    p.ring = 0.8f;
    p.penv = PE_DROP; p.penvDest = PD_O2; p.penvSt = 24; p.penvMs = 180; p.penvCurve = 2;
    p.velPenvLo = 0.5f; p.velPenvHi = 1.5f;
    p.flt = FLT_HP; p.fc = 300; p.postLpHz = 9000;
    p.laneA = LA_ASYM; p.asymR = 0; p.asymK = 1; p.fuzzDb = 30;
    p.tubeDb = 20; p.phOn = true; p.phBeats = 0.5f;
    p.blend = 0.7f;
    p.aenv = {0.002f, 0.3f, 1.0f, 0.25f};
    p.mw.o2St = 11;
    v.push_back(p);

    // 14. SYNC RIPPER: a tearing sync sweep, fuzzed into a rip
    p = leadBase();
    p.name = "SYNC RIPPER"; p.tag = "TEARING HARD-SYNC SWEEP";
    p.o1 = osc(OSC_SAW, 0, 0, -120); p.o1.uni = 2; p.o1.uniCents = 9;   // master only
    p.o2 = osc(OSC_SAW, 7); p.o2.sync = true; p.o2.uni = 2; p.o2.uniCents = 9; p.o2.spread = 0.4f;
    p.penv = PE_DROP; p.penvDest = PD_O2; p.penvSt = 23; p.penvMs = 350; p.penvCurve = 2;
    p.flt = FLT_LP12; p.fc = 8000;
    p.fuzzDb = 36; p.crushBits = 10; p.crushHz = 16000; p.crushMix = 0.25f;
    p.tubeDb = 24; p.blend = 0.65f; p.cab = true;
    p.lfoShape = SH_TRI; p.lfoBeats = 0.5f; p.lfoO2St = 5;
    p.aenv = {0.002f, 0.3f, 1.0f, 0.25f};
    p.mw.vibCents = 0; p.mw.o2St = 17;
    v.push_back(p);

    // 15. DEMON SNARL: a demon-scaled mouth talking in 16ths through two drives
    p = leadBase();
    p.name = "DEMON SNARL"; p.tag = "DEMON MOUTH TALKING IN 16THS";
    p.o1 = osc(OSC_FMFB); p.o1.fb = 1.2f; p.o2 = osc(OSC_SAW, -12, 0, -4);
    p.nz[0] = noise(NZ_RING, -16);
    p.flt = FLT_FORMANT; p.demon = 0.6f; p.vowel = 0;
    p.lfoShape = SHP_STEP16; p.lfoBeats = 0.25f; p.lfoMorph = 1;
    seq(p.step16, {0, 0, 2, 4, 1, 0, 3, 4, 0, 2, 2, 4, 1, 3, 0, 4});
    p.velVowel = 2;
    p.hpf = 120; p.glideMs = 25; p.postHpf = 220;   // (150: the energy piled up at 200 Hz)
    p.humpDb = 8; p.humpHz = 1400;   // (added: the demon mouth needs bite on top)
    p.fuzzDb = 34; p.tubeDb = 26; p.blend = 0.55f; p.velBlend = 0.4f;
    p.fbr = FBR_COMB; p.fbrRatio = 0.5f; p.fbrFb = 0.6f; p.fbrDampHz = 5000; p.fbrMix = 0.3f;
    p.comp = 0.8f;
    p.aenv = {0.002f, 0.3f, 1.0f, 0.2f};
    p.mw.vibCents = 0; p.mw.demon = -0.1f;
    v.push_back(p);

    // ================================================================ BASS / TALKERS
    // 16. FM GRINDER: inharmonic FM folded, with a comb at the same inharmonic ratio
    p = riffBase();
    p.name = "FM GRINDER"; p.cat = "BASS"; p.tag = "CLANGING FM GIRDER";
    p.o1 = osc(OSC_FM2); p.o1.ratio = 1.41f; p.o1.index = 3.5f; p.o1.fb = 0.3f;
    p.o2 = osc(OSC_FM2, 0, 9, -6); p.o2.ratio = 3.5f; p.o2.index = 2;
    p.fenv = {0.0005f, 0.15f, 0.4f, 0.15f}; p.fenvIndex = 3;
    p.flt = FLT_BP; p.fc = 1200; p.res = 0.3f; p.key = 0.4f; p.postLpHz = 6000;
    p.preDb = 6;
    p.laneA = LA_FOLD; p.foldG = 4; p.fuzzDb = 30; p.tubeDb = 26; p.blend = 0.5f;
    p.fbr = FBR_COMB; p.fbrRatio = 1.41f; p.fbrFb = 0.5f; p.fbrMix = 0.25f;
    p.pmShape = SHP_SEQ; p.pmBeats = 0.25f; p.pmFmIdx = 2;
    seq(p.pmSeq, {0, 1, -1, 0.5f, 1, -0.5f, 0, 1, -1, 0.5f, 1, 0, -0.5f, 1, -1, 0.5f});
    p.mw.fmIndex = 3; p.mw.combMix = 0.25f;
    v.push_back(p);

    // 17. WOBBLE JAW: tempo-locked vowel sequences over a crushed saw wall
    p = Patch{};
    p.name = "WOBBLE JAW"; p.cat = "BASS"; p.tag = "TALKING VOWEL WOBBLE, 1/8";
    p.o1 = osc(OSC_SAW); p.o1.uni = 3; p.o1.uniCents = 10; p.o1.spread = 0.4f;
    p.o2 = pulsr(0.7f, 0, 0, -3);
    p.preDb = 12;
    p.flt = FLT_FORMANT; p.demon = 0.85f;
    p.lfoShape = SHP_STEP16; p.lfoBeats = 0.5f; p.lfoMorph = 1;
    seq(p.step16, {0, 4, 1, 3, 0, 2, 4, 1, 3, 0, 4, 2, 1, 4, 0, 3});
    p.hpf = 140; p.humpDb = 6; p.humpHz = 800;
    p.fuzzDb = 32; p.crushBits = 10; p.crushHz = 14000; p.crushMix = 0.3f;
    p.tubeDb = 24; p.blend = 0.6f; p.cab = true; p.comp = 0.7f;
    p.vmode = VM_LEGATO; p.voices = 1; p.glideMs = 20;
    p.aenv = {0.002f, 0.3f, 1.0f, 0.12f};
    p.velDrive = 4;
    p.mw.lfoSteps = true;
    v.push_back(p);

    // 18. TEAR BASS: beating detune through an asymmetric drive and a negative comb
    p = Patch{};
    p.name = "TEAR BASS"; p.cat = "BASS"; p.tag = "RIPPING DETUNED LOW-MID TEAR";
    p.o1 = osc(OSC_SAW); p.o1.uni = 2; p.o1.uniCents = 6; p.o1.spread = 0.25f;
    p.o2 = osc(OSC_SAW, 0, 14); p.o2.uni = 2; p.o2.uniCents = 6; p.o2.spread = 0.25f;
    p.preDb = 12;
    p.humpDb = 6; p.humpHz = 1100; p.shelfDb = 3;   // (brighter than the design: it purred instead of ripping)
    p.flt = FLT_LP24; p.fc = 2200; p.res = 0.35f; p.key = 0.5f; p.envOct = 2.5f;
    p.fenv = {0.0005f, 0.3f, 0.4f, 0.15f};
    p.vmode = VM_MONO; p.voices = 1; p.hpf = 120;
    p.laneA = LA_ASYM; p.asymR = 0.5f; p.asymK = 1; p.fuzzDb = 30;
    p.tubeDb = 28; p.phOn = true; p.phHz = 0.15f; p.phDepth = 0.7f; p.phFb = 0.7f;
    p.blend = 0.45f;
    p.fbr = FBR_COMB; p.fbrRatio = 1; p.fbrFb = -0.6f; p.fbrIe = 0.3f; p.fbrMix = 0.3f;
    p.cab = true; p.comp = 0.7f; p.postHpf = 200;
    p.aenv = {0.001f, 0.3f, 1.0f, 0.1f};
    p.velDrive = 4;
    p.mw.combFbTo = -0.9f; p.mw.phRateMul = 4;
    v.push_back(p);

    // 19. SUB NOISE (sub-focused 1 of 2): clean sub + a pitched, crushed noise buzz on top
    p = Patch{};
    p.name = "SUB NOISE"; p.cat = "BASS"; p.tag = "CLEAN SUB + GATED NOISE BUZZ";
    p.o1 = osc(OSC_SINE);
    p.subOn = true; p.subOct = 0; p.subDb = 0;
    p.nz[0] = noise(NZ_GATED, 0); p.nz[0].rateMul = 1;
    p.flt = FLT_BP; p.fc = 2500; p.res = 0.2f; p.postLpHz = 6000;
    p.vmode = VM_MONO; p.voices = 1;
    p.hpf = 200;
    p.fuzzDb = 38; p.crushBits = 8; p.crushHz = 12000; p.crushMix = 0.4f;
    p.tubeDb = 20; p.blend = 0.7f;
    p.lowShelfDb = 4; p.comp = 0.8f;
    p.aenv = {0.001f, 0.3f, 1.0f, 0.08f};
    p.velDrive = 4;
    p.def[D_SUB] = 0.75f;
    p.mw.nzRateMul = 2;
    v.push_back(p);

    // 20. ABYSS (sub-focused 2 of 2): clean sub floor under a two-octave-up fuzz body
    p = Patch{};
    p.name = "ABYSS"; p.cat = "BASS"; p.tag = "SUB FLOOR, OCTAVE FUZZ, BLOOMS";
    p.o1 = osc(OSC_SINE); p.o2 = osc(OSC_SAW, 12, 0, 0);   // (o2 at 0 dB, LP 1.8 kHz, hump: the fuzz top was inaudible)
    p.subOn = true; p.subOct = -1; p.subDb = -13;   // (-2 in the design buried the fuzz body)
    p.preDb = 12;
    p.flt = FLT_LP24; p.fc = 3000; p.res = 0.3f;
    p.vmode = VM_LEGATO; p.voices = 1; p.glideMs = 30;
    p.hpf = 150; p.humpDb = 7; p.humpHz = 1100;
    p.laneA = LA_RECT; p.rectOct = 1.0f; p.fuzzDb = 36; p.tubeDb = 24; p.blend = 0.6f;
    p.lowShelfDb = 1;
    p.fbr = FBR_HOWL; p.howlH = 3; p.howlGmax = 1.1f; p.howlDb = -18;
    p.comp = 0.9f; p.compPost = true; p.postHpf = 110;   // (added: the clean sub is the only low end)
    p.aenv = {0.002f, 0.3f, 1.0f, 0.6f};
    p.def[D_SUB] = 0.5f;
    p.mw.cutOct = 2; p.mw.driveDb = 6;   // (the filter alone barely moved the fuzz body)
    v.push_back(p);

    // ================================================================ STABS / HITS
    // 21. DISSONANCE (poly 4): one key = a horror interval; the decay swells back up
    p = Patch{};
    p.name = "DISSONANCE"; p.cat = "HIT"; p.tag = "TRITONE HORROR STAB";
    p.o1 = osc(OSC_SAW); p.o1.uni = 3; p.o1.uniCents = 18; p.o1.spread = 0.6f;
    p.o2 = osc(OSC_SAW, 6, 0, -3);
    p.preDb = 12;
    p.flt = FLT_LP24; p.fc = 4000; p.envOct = 1;
    p.fenv = {0.0005f, 0.25f, 0.3f, 0.25f};
    p.aenv = {0.001f, 0.6f, 0.2f, 0.3f};
    p.hpf = 150; p.humpDb = 7; p.humpHz = 1800; p.shelfDb = 3;   // (added presence: the stab was too dark)
    p.fuzzDb = 24; p.tubeDb = 12; p.blend = 0.5f;
    p.comp = 0.9f; p.compPost = true;
    p.plate = 0.18f; p.rt60 = 3; p.echoBeats = 0.75f; p.echoFb = 0.3f; p.echoMix = 0.15f;
    p.voices = 4; p.randomPhase = true;
    p.mw.o2St = 7;
    v.push_back(p);

    // 22. ANVIL (poly 4): a struck girder: fuzzed FM clang + a ringing comb
    p = Patch{};
    p.name = "ANVIL"; p.cat = "HIT"; p.tag = "STRUCK GIRDER, RINGING COMB";
    p.o1 = osc(OSC_FM2); p.o1.ratio = 2.76f; p.o1.index = 6;
    p.fmIdxEnv = true; p.fenv = {0.0005f, 0.4f, 0.083f, 0.4f};
    p.o2 = osc(OSC_SINE);
    p.penv = PE_DROP; p.penvDest = PD_O2; p.penvSt = 24; p.penvMs = 120; p.penvCurve = 2;
    p.velPenvLo = 0.5f; p.velPenvHi = 1.0f;
    p.nz[0] = noise(NZ_WHITE, -6); p.nz[0].bpHz = 1200; p.nz[0].res = 0.3f; p.nz[0].burstMs = 80;
    p.hpf = 100;
    p.fuzzDb = 30; p.tubeDb = 24; p.blend = 0.5f;
    p.fbr = FBR_COMB; p.fbrRatio = 2.76f; p.fbrFb = 0.85f; p.fbrDampHz = 9000; p.fbrMix = 0.4f; p.postHpf = 160;
    p.comp = 0.9f; p.compPost = true;
    p.aenv = {0.0005f, 1.8f, 0.0f, 1.8f};
    p.plate = 0.3f; p.rt60 = 5; p.spring = 0.12f;
    p.voices = 4; p.velAmp = 0.6f; p.velDrive = 9;
    p.mw.combFbTo = 0.95f; p.mw.revMul = 1.5f; p.mw.fmIndex = 1.5f;   // (the first two alone were not audible)
    v.push_back(p);

    // 23. HELL HORN: a scooped brass BLAT on every stab
    p = Patch{};
    p.name = "HELL HORN"; p.cat = "HIT"; p.tag = "SCOOPED BRASS BLAT";
    p.o1 = osc(OSC_SAW); p.o1.uni = 5; p.o1.uniCents = 14; p.o1.spread = 0.5f;
    p.o2 = osc(OSC_SAW, 12, 0, -8);
    p.penv = PE_DROP; p.penvSt = -3; p.penvMs = 40; p.penvCurve = 1;
    p.preDb = 9;
    p.flt = FLT_LP24; p.fc = 700; p.res = 0.2f; p.envOct = 3;
    p.fenv = {0.015f, 0.3f, 0.5f, 0.2f}; p.velFenvLo = 0.5f; p.velFenvHi = 1.2f;
    p.vmode = VM_MONO; p.voices = 1;
    p.hpf = 130; p.humpDb = 7; p.humpHz = 1200;
    p.fuzzDb = 30; p.tubeDb = 26; p.blend = 0.5f;
    p.cab = true; p.comp = 0.8f; p.postHpf = 180;
    p.aenv = {0.002f, 0.3f, 1.0f, 0.2f};
    p.lfoShape = SH_TRI; p.lfoBeats = 0.5f;
    p.velDrive = 4;
    p.mw.lfoCut = 1.5f;
    v.push_back(p);

    // 24. WAR DRUM (poly 4): drums through the pedal array: crushed, starved percussion
    p = Patch{};
    p.name = "WAR DRUM"; p.cat = "HIT"; p.tag = "DRUM KIT THROUGH THE PEDALS";
    p.o1 = osc(OSC_SINE);
    p.penv = PE_DROP; p.penvSt = 24; p.penvMs = 25; p.penvCurve = 3;
    p.velPenvLo = 0.6f; p.velPenvHi = 1.2f;
    p.nz[0] = noise(NZ_WHITE, 0); p.nz[0].hpHz = 2000; p.nz[0].burstMs = 45;   // (louder, longer snap: the crack)
    p.nz[1] = noise(NZ_HUM, -12);
    p.aenv = {0.0005f, 0.35f, 0.0f, 0.35f};
    p.hpf = 70; p.humpDb = 9; p.humpHz = 1500; p.postHpf = 120;   // (added: the body sits under a crushed mid crack)
    p.laneA = LA_STARVE; p.starveS = 0.6f; p.fuzzDb = 32;
    p.crushPre = true; p.crushBits = 6; p.crushHz = 16000; p.crushMix = 0.7f;   // (harder than the design: 9 bit / 35 % was inaudible)
    p.tubeDb = 22; p.blend = 0.6f;
    p.fbr = FBR_COMB; p.fbrRatio = 1; p.fbrFb = 0.4f; p.fbrMix = 0.15f;
    p.comp = 0.9f; p.compPost = true;
    p.spring = 0.25f;
    p.voices = 4; p.velAmp = 0.6f; p.velDrive = 9;
    p.lfoShape = SH_SQR; p.lfoHz = 31;
    p.mw.lfoAmp = 0.4f;
    v.push_back(p);

    // ================================================================ FX / RHYTHMIC
    // 25. GLITCHER: tempo-locked stutters of the chug's own attack, rolling into a buzz
    p = riffBase();
    p.name = "GLITCHER"; p.cat = "FX"; p.tag = "STUTTERS ITS OWN ATTACK";
    p.o1 = osc(OSC_SAW); p.o2 = pulsr(0.5f, 0, 0, -3);
    p.flt = FLT_LP12; p.fc = 6000;
    p.fuzzDb = 34; p.crushBits = 8; p.crushKey = 16; p.crushMix = 0.5f;
    p.tubeDb = 22; p.blend = 0.6f;
    p.stMask = pat("....RR..R...RRRR", 'R'); p.stRollMask = pat("............RRRR", 'R');
    p.stSlice = 0.125f; p.stPitch = -0.7f; p.stAlways = true;
    p.def[D_CHOP] = chopDef(4);
    p.mw.sliceMul = 0.25f;
    v.push_back(p);

    // 26. PITCH DIVE: a fuzzed saw falling three octaves, crushing and howling all the way
    p = Patch{};
    p.name = "PITCH DIVE"; p.cat = "FX"; p.tag = "3-OCTAVE FUZZ DIVE BOMB";
    p.o1 = osc(OSC_SAW); p.o1.uni = 3; p.o1.uniCents = 12; p.o1.spread = 0.4f;
    p.o2 = pulsr(0.6f);
    p.penv = PE_DIVE; p.penvSt = -36; p.penvHoldMs = 30; p.penvMs = 900; p.penvCurve = 3;
    p.vmode = VM_MONO; p.voices = 1; p.hpf = 120; p.pbRange = 12;
    p.fuzzDb = 40; p.crushBits = 8; p.crushHz = 10000; p.crushMix = 0.35f;
    p.tubeDb = 26; p.blend = 0.7f;
    p.fbr = FBR_HOWL; p.howlH = 2; p.howlGmax = 1.2f; p.howlDb = -14;
    p.comp = 0.8f; p.postHpf = 200;
    p.spring = 0.2f;
    p.aenv = {0.001f, 0.3f, 1.0f, 0.4f};
    p.velDrive = 4;
    p.mw.penvSt = -12;
    v.push_back(p);

    // 27. TEAR RISER (poly 4): rises for 4 bars and gets more torn: crusher degrades, comb sharpens
    p = Patch{};
    p.name = "TEAR RISER"; p.cat = "FX"; p.tag = "4-BAR RISER THAT TEARS APART";
    p.o1 = osc(OSC_SHEPARD);   // (the design's rising saw on osc 2 was never heard in 2.0: left out, so old projects keep their sound)
    p.penv = PE_DIVE; p.penvDest = PD_O2; p.penvBars = 4; p.penvCurve = 1; p.penvCutOct = 4.32f;
    p.nz[0] = noise(NZ_WHITE, -6);
    p.flt = FLT_BP; p.fc = 300; p.res = 0.3f;
    p.hpf = 150;
    p.fuzzDb = 32; p.crushBits = 8; p.crushHz = 24000; p.crushMix = 0.4f;
    p.pmShape = SHP_RAMP; p.pmBars = 4; p.pmCrushOct = -3; p.pmCombRatioOct = 2;
    p.tubeDb = 20; p.phOn = true; p.phBeats = 0.25f;
    p.blend = 0.6f;
    p.fbr = FBR_COMB; p.fbrRatio = 1; p.fbrFb = 0.7f; p.fbrMix = 0.3f;
    p.comp = 1.0f; p.compPost = true;
    p.plate = 0.3f; p.rt60 = 4;
    p.aenv = {0.3f, 0.3f, 1.0f, 1.5f};
    p.voices = 4; p.randomPhase = true;
    p.mw.riseMul = 4;
    v.push_back(p);

    // 28. SIREN: a distorted, ring-edged alarm wail
    p = Patch{};
    p.name = "SIREN"; p.cat = "FX"; p.tag = "RING-EDGED ALARM WAIL";
    p.o1 = osc(OSC_PULSE); p.o1.pw = 0.4f; p.o2 = osc(OSC_SAW, 7);
    p.ring = 0.35f;
    p.lfoShape = SH_TRI; p.lfoBeats = 2; p.lfoPitchSt = 5; p.lfoFixed = true;
    p.flt = FLT_BP; p.fc = 1500; p.res = 0.45f; p.key = 1.0f;
    p.vmode = VM_LEGATO; p.voices = 1; p.glideMs = 30; p.pbRange = 12; p.hpf = 200;
    p.fuzzDb = 34; p.tubeDb = 22; p.phOn = true; p.phBeats = 1;
    p.blend = 0.6f;
    p.echoBeats = 1.5f; p.echoFb = 0.35f; p.echoMix = 0.25f; p.echoSatDb = 15; p.spring = 0.18f;
    p.comp = 0.6f;
    p.aenv = {0.005f, 0.3f, 1.0f, 0.3f};
    p.mw.lfoRateMul = 8; p.mw.driveDb = 4;   // (the wheel winds the siren up: faster and harder)
    v.push_back(p);

    // 29. SHREDDER: random reversed micro-slices with screaming comb tones
    p = Patch{};
    p.name = "SHREDDER"; p.cat = "FX"; p.tag = "TORN INTO REVERSED SLIVERS";
    p.o1 = osc(OSC_SAW);
    p.nz[0] = noise(NZ_HUM, 0); p.nz[1] = noise(NZ_RING, -6);
    p.flt = FLT_LP12; p.snarl = SN_HARD; p.fc = 3000; p.res = 0.5f;
    p.lfoShape = SH_SH; p.lfoBeats = 0.125f; p.lfoCut = 2; p.lfoCombSteps = 5;
    p.vmode = VM_MONO; p.voices = 1; p.hpf = 150;
    p.laneA = LA_STARVE; p.starveS = 0.4f; p.fuzzDb = 38;
    p.crushBits = 7; p.crushHz = 9000; p.crushMix = 0.4f;
    p.tubeDb = 24; p.blend = 0.65f;
    p.fbr = FBR_COMB; p.fbrRatio = 1; p.fbrFb = 0.6f; p.fbrMix = 0.35f;
    p.stMask = 0xFFFF; p.stRand = true; p.stSlice = 0.0625f; p.stRev = 0.33f; p.stAlways = true;
    p.comp = 0.6f; p.postHpf = 200;
    p.aenv = {0.002f, 0.3f, 1.0f, 0.15f};
    p.def[D_CHOP] = chopDef(6);
    p.mw.sliceMul = 0.5f; p.mw.revProbTo = 0.5f;
    v.push_back(p);

    // 30. GATE MACHINE: hold one note: a gated power-fifth fuzz wall breathes in tempo
    p = riffBase();
    p.name = "GATE MACHINE"; p.cat = "FX"; p.tag = "GATED POWER-FIFTH WALL";
    p.o1 = osc(OSC_SAW); p.o1.uni = 5; p.o1.uniCents = 16; p.o1.spread = 0.5f;
    p.o2 = osc(OSC_PULSE, 7, 0, -2); p.o2.pw = 0.5f;
    p.nz[0] = noise(NZ_GATED, -14); p.nz[0].rateHz = 36.7f;
    p.preDb = 12;
    p.flt = FLT_LP12; p.snarl = SN_SOFT; p.fc = 4000;
    p.lfoShape = SH_SAWDN; p.lfoBeats = 4; p.lfoCut = 1.5f;
    p.fuzzDb = 38; p.crushPre = true; p.crushBits = 10; p.crushHz = 18000; p.crushMix = 0.3f;
    p.tubeDb = 28; p.phOn = true; p.phBeats = 0.5f;
    p.blend = 0.55f;
    p.chopPattern = pat("x.xx.xx.xx.xx..x"); p.chopOwn = true;
    p.echoBeats = 0.25f; p.echoFb = 0.3f; p.echoMix = 0.1f;
    p.def[D_CHOP] = chopDef(4);
    p.mw.chopX2 = true;
    v.push_back(p);

    // ================================================================ PAD / DRONE
    // 31. HELL CHOIR (poly 8): distorted shouted vowels; chords roar back up on release
    p = Patch{};
    p.name = "HELL CHOIR"; p.cat = "PAD"; p.tag = "SHOUTED DEMON CHOIR";
    p.o1 = osc(OSC_SAW); p.o1.uni = 3; p.o1.uniCents = 12; p.o1.spread = 0.7f;
    p.o2 = pulsr(1.2f, 0, 0, -6);
    p.nz[0] = noise(NZ_WHITE, -20);
    p.preDb = 12;
    p.flt = FLT_FORMANT; p.demon = 0.8f; p.vowel = 0;
    p.lfoShape = SH_SMOOTH; p.lfoHz = 0.3f; p.lfoMorph = 0.8f;
    p.velVowel = 0.8f;
    p.fenv = {0.0005f, 0.15f, 0.0f, 0.15f}; p.fenvDemon = 0.1f;
    p.aenv = {0.025f, 0.3f, 1.0f, 1.6f};
    p.hpf = 150; p.humpDb = 6; p.humpHz = 2200;   // (added: the shout needs an edge)
    p.fuzzDb = 18; p.tubeDb = 22; p.blend = 0.4f;   // (tube 14 -> 22: the shout was barely distorted; poly lane A stays <= 18)
    p.comp = 0.9f; p.compPost = true;
    p.plate = 0.3f; p.rt60 = 5; p.echoBeats = 1.5f; p.echoFb = 0.3f; p.echoMix = 0.12f;
    p.randomPhase = true; p.velAmp = 0.5f;
    p.mw.demon = -0.25f; p.mw.driveDb = 6;
    v.push_back(p);

    // 32. DREAD DRONE (poly 4): a semitone rub through a starved fuzz and a howling resonator
    p = Patch{};
    p.name = "DREAD DRONE"; p.cat = "PAD"; p.tag = "SEMITONE RUB, STARVED + HOWL";
    p.o1 = osc(OSC_SINE); p.o2 = osc(OSC_SINE, 1, 0, -3);
    p.nz[0] = noise(NZ_HUM, 0);
    p.preDb = 12;
    p.flt = FLT_BP; p.fc = 1000; p.res = 0.6f;
    p.lfoShape = SH_SH; p.lfoBeats = 0.5f; p.lfoCut = 1.5f;
    p.aenv = {0.9f, 0.3f, 1.0f, 3.0f};
    p.hpf = 120;
    p.laneA = LA_STARVE; p.starveS = 0.5f; p.fuzzDb = 34;
    p.crushPre = true; p.crushBits = 9; p.crushHz = 14000; p.crushMix = 0.3f;
    p.tubeDb = 20; p.phOn = true; p.phHz = 0.07f; p.phDepth = 0.8f; p.phFb = 0.7f;
    p.blend = 0.6f;
    p.fbr = FBR_HOWL; p.howlH = 3; p.howlGmax = 1.25f; p.howlDb = -10;
    p.comp = 1.0f; p.compPost = true;
    p.spring = 0.35f; p.plate = 0.3f; p.rt60 = 4;
    p.voices = 4; p.randomPhase = true;
    p.mw.humDb = 6; p.mw.lfoRateMul = 4; p.mw.starveTo = 0.9f;
    v.push_back(p);

    // ================================================================ SECOND BANK (2.1)
    // New patches go here, never above: the first 32 are what saved projects select. They use DOUBLE,
    // PUNCH and the miked cabinets, which the old ones leave off.
    // 33. TWIN SAWS: two takes of a three-saw riff, hard left and right
    p = riffBase();
    p.name = "TWIN SAWS"; p.tag = "DOUBLE-TRACKED SAW RIFF";
    p.o1 = osc(OSC_SAW); p.o1.uni = 3; p.o1.uniCents = 7; p.o1.spread = 0.2f;
    p.o2 = osc(OSC_SAW, 12, 4, -9);
    p.preDb = 14;
    p.flt = FLT_LP24; p.fc = 2600; p.res = 0.2f; p.key = 0.4f; p.envOct = 1.6f;
    p.fenv = {0.0005f, 0.07f, 0.35f, 0.05f};
    p.hpf = 160; p.humpDb = 9; p.humpHz = 1500; p.postHpf = 210; p.dipDb = 4;
    p.fuzzDb = 36; p.tubeDb = 28; p.blend = 0.55f;
    p.pmShape = SHP_SEQ; p.pmBeats = 0.5f; p.pmDriveDb = 4; p.pmCutOct = 0.4f;
    seq(p.pmSeq, {0.5f, -0.5f, 0, 1, 0, -0.5f, 0.5f, -1, 0.5f, 0, -0.5f, 1, 0, 0.5f, -1, 1});
    p.mw.cutOct = 1.5f; p.mw.res = 0.3f;
    extras(p, 0.85f, 0.4f, C_MODERN);
    v.push_back(p);

    // 34. SLUDGE LORD: slow, low and swampy: octave fuzz in a dark cabinet
    p = riffBase();
    p.name = "SLUDGE LORD"; p.tag = "SLOW SWAMP FUZZ, DARK CAB";
    p.o1 = pulsr(1.2f); p.o2 = osc(OSC_SAW, -12, 6, -3);
    p.flt = FLT_LP24; p.fc = 1600; p.res = 0.3f; p.key = 0.5f; p.envOct = 1.2f;
    p.fenv = {0.002f, 0.35f, 0.5f, 0.2f};
    p.aenv = {0.001f, 0.3f, 1.0f, 0.18f};
    p.hpf = 150; p.humpDb = 9; p.humpHz = 1100; p.postHpf = 190; p.shelfDb = 4;
    p.laneA = LA_RECT; p.rectOct = 0.4f; p.fuzzDb = 40; p.tubeDb = 34; p.blend = 0.6f;
    p.phOn = true; p.phHz = 0.11f; p.phDepth = 0.6f; p.phFb = 0.5f;
    p.fbr = FBR_HOWL; p.howlH = 2; p.howlGmax = 1.15f; p.howlDb = -14;
    p.dipDb = 1; p.spring = 0.12f;
    p.mw.octMixTo = 1.0f; p.mw.phDepth = 0.4f;
    extras(p, 0.7f, 0.2f, C_DARK);
    v.push_back(p);

    // 35. PALM MUTE: short, percussive and tight: the pick, then a thud
    p = riffBase();
    p.name = "PALM MUTE"; p.tag = "TIGHT MUTED CHUG, ALL ATTACK";
    p.o1 = osc(OSC_SAW); p.o2 = pulsr(0.5f, 0, 5, -3);
    p.flt = FLT_LP24; p.fc = 1000; p.res = 0.35f; p.key = 0.4f; p.envOct = 2.8f;
    p.fenv = {0.0005f, 0.06f, 0.1f, 0.03f}; p.velFenvLo = 0.6f; p.velFenvHi = 1.25f;
    p.aenv = {0.0005f, 0.22f, 0.12f, 0.2f};
    p.hpf = 170; p.humpDb = 9; p.humpHz = 1700; p.postHpf = 150; p.dipDb = 4;
    p.fuzzDb = 34; p.tubeDb = 28; p.blend = 0.55f;
    p.comp = 0.7f; p.spring = 0.05f;
    p.pmShape = SHP_SEQ; p.pmBeats = 0.25f; p.pmCutOct = 0.6f; p.pmDriveDb = 3;
    seq(p.pmSeq, {1, -0.5f, 0, -1, 0.5f, -0.5f, 1, 0, -1, 0.5f, 0, -0.5f, 1, -1, 0.5f, 0});
    p.mw.fdecMul = 4; p.mw.cutOct = 1;
    extras(p, 0.75f, 0.45f, C_MODERN);
    v.push_back(p);

    // 36. DROP GATE: hold a low note: a 16th gate plays the breakdown, a comb a fourth down growls under it
    p = riffBase();
    p.name = "DROP GATE"; p.tag = "HOLD ONE NOTE: BREAKDOWN GATE";
    p.o1 = pulsr(0.45f); p.o2 = osc(OSC_SAW, 0, 8, -4);
    p.flt = FLT_LP24; p.fc = 2400; p.res = 0.3f; p.key = 0.5f; p.envOct = 1;
    p.humpDb = 10; p.humpHz = 1600; p.postHpf = 210; p.dipDb = 4;
    p.laneA = LA_ASYM; p.asymR = 0.35f; p.asymK = 1.2f; p.fuzzDb = 38; p.tubeDb = 26; p.blend = 0.65f;
    p.fbr = FBR_COMB; p.fbrRatio = 0.749f; p.fbrFb = 0.55f; p.fbrDampHz = 4500; p.fbrMix = 0.3f;
    p.pmShape = SHP_SEQ; p.pmBeats = 1; p.pmCombRatioOct = 0.415f; p.pmDriveDb = 3;
    seq(p.pmSeq, {0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 0, -1});
    p.chopPattern = pat("xx.x..xx.x..x.xx"); p.chopOwn = true;
    p.def[D_CHOP] = chopDef(4);
    p.mw.chopX2 = true; p.mw.res = 0.3f;
    extras(p, 0.6f, 0.3f, C_MODERN);
    v.push_back(p);

    // 37. 808 INFERNO: a dropping sine whose overtones burn on top of a clean sub
    p = Patch{};
    p.name = "808 INFERNO"; p.cat = "BASS"; p.tag = "LONG 808, BURNING OVERTONES";
    p.o1 = osc(OSC_SINE); p.o2 = osc(OSC_FMFB, 12, 0, -10); p.o2.fb = 0.8f;
    p.subOn = true; p.subOct = 0; p.subDb = 4; p.subFollow = true;
    p.penv = PE_DROP; p.penvSt = 14; p.penvMs = 70; p.penvCurve = 3; p.velPenvLo = 0.6f; p.velPenvHi = 1.1f;
    p.preDb = 6;
    p.flt = FLT_LP12; p.fc = 3500; p.envOct = 0.8f; p.fenv = {0.0005f, 0.4f, 0.2f, 0.2f};
    p.vmode = VM_LEGATO; p.voices = 1; p.glideMs = 70;
    p.hpf = 110; p.humpDb = 8; p.humpHz = 1800; p.postHpf = 160;
    p.fuzzDb = 34; p.tubeDb = 32; p.blend = 0.65f;
    p.comp = 0.7f; p.shelfDb = 5;
    p.aenv = {0.0005f, 2.6f, 0.0f, 0.35f};
    p.pmShape = SH_TRI; p.pmBeats = 0.5f; p.pmCutOct = 1.2f; p.pmDriveDb = 9; p.pmPhOct = 1.5f;
    p.phOn = true; p.phHz = 0.3f; p.phDepth = 0.9f; p.phFb = 0.65f;
    p.velDrive = 6;
    p.def[D_SUB] = 0.6f; p.def[D_GRIT] = 0.75f;
    p.mw.driveDb = 8; p.mw.cutOct = 1.5f;
    extras(p, 0.4f, 0.5f, C_PATCH);
    v.push_back(p);

    // 38. REESE WAR: two saws grinding against each other, wide above a mono low end
    p = Patch{};
    p.name = "REESE WAR"; p.cat = "BASS"; p.tag = "WIDE GRINDING REESE";
    p.o1 = osc(OSC_SAW, 0, -13); p.o2 = osc(OSC_SAW, 0, 13);
    p.preDb = 9;
    p.flt = FLT_LP24; p.fc = 3400; p.res = 0.3f; p.key = 0.5f; p.envOct = 0.5f;
    p.fenv = {0.01f, 0.5f, 0.5f, 0.2f};
    p.lfoShape = SH_SINE; p.lfoBeats = 8; p.lfoCut = 0.9f;
    p.vmode = VM_LEGATO; p.voices = 1; p.glideMs = 60;
    p.hpf = 120; p.humpDb = 11; p.humpHz = 2300;
    p.fuzzDb = 24; p.tubeDb = 32; p.blend = 0.4f;
    p.phOn = true; p.phHz = 0.13f; p.phDepth = 0.8f; p.phFb = 0.6f;
    p.comp = 0.7f; p.postHpf = 205; p.shelfDb = 8;
    p.aenv = {0.004f, 0.3f, 1.0f, 0.12f};
    p.velDrive = 4;
    p.mw.cutOct = 2; p.mw.phRateMul = 6;
    extras(p, 0.9f, 0.0f, C_OPEN);
    v.push_back(p);

    // 39. NEURO SNAP: a mouth that bites on every 16th
    p = Patch{};
    p.name = "NEURO SNAP"; p.cat = "BASS"; p.tag = "SNAPPING VOWEL BASS, 1/16";
    p.o1 = osc(OSC_FM2); p.o1.ratio = 1; p.o1.index = 2.5f; p.o1.fb = 0.3f; p.o2 = osc(OSC_SAW, 0, 7, -3);
    p.penv = PE_DROP; p.penvSt = 7; p.penvMs = 35; p.penvCurve = 2;
    p.preDb = 14;
    p.flt = FLT_FORMANT; p.demon = 0.75f; p.fenvDemon = 0.25f; p.fenv = {0.0005f, 0.12f, 0.0f, 0.1f};
    p.lfoShape = SHP_STEP16; p.lfoBeats = 0.25f; p.lfoMorph = 1; p.lfoIndex = 0.6f;
    seq(p.step16, {0, 3, 0, 4, 1, 1, 4, 0, 0, 3, 4, 0, 2, 0, 4, 3});
    p.vmode = VM_MONO; p.voices = 1;
    p.hpf = 120; p.humpDb = 7; p.humpHz = 1500;
    p.laneA = LA_FOLD; p.foldG = 3; p.fuzzDb = 32; p.tubeDb = 28; p.blend = 0.45f;
    p.comp = 0.8f; p.postHpf = 120;
    p.aenv = {0.0005f, 0.3f, 1.0f, 0.06f};
    p.velDrive = 4; p.velVowel = 1;
    p.mw.lfoRateMul = 2; p.mw.demon = -0.2f;
    extras(p, 0.5f, 0.55f, C_PATCH);
    v.push_back(p);

    // 40. BRAAM GATE: a wall of low brass that swells, then breaks up in a gate
    p = Patch{};
    p.name = "BRAAM GATE"; p.cat = "HIT"; p.tag = "TRAILER BRASS, CHOPPED TAIL";
    p.o1 = osc(OSC_SAW); p.o1.uni = 5; p.o1.uniCents = 16; p.o1.spread = 0.6f;
    p.o2 = osc(OSC_SAW, -12, 5, -4);
    p.penv = PE_DROP; p.penvSt = -2; p.penvMs = 90; p.penvCurve = 1;
    p.preDb = 9;
    p.flt = FLT_LP24; p.fc = 1500; p.res = 0.25f; p.key = 0.3f; p.envOct = 3.4f;
    p.fenv = {0.16f, 1.6f, 0.35f, 0.6f}; p.velFenvLo = 0.6f; p.velFenvHi = 1.15f;
    p.hpf = 100; p.humpDb = 10; p.humpHz = 2300; p.postHpf = 170; p.shelfDb = 10;
    p.fuzzDb = 28; p.tubeDb = 26; p.blend = 0.5f;
    p.comp = 0.7f;
    p.plate = 0.28f; p.rt60 = 6; p.spring = 0.08f;
    p.aenv = {0.012f, 0.3f, 1.0f, 0.9f};
    p.chopPattern = pat("xxxx.x.xx.x.x.x."); p.chopOwn = true;
    p.def[D_CHOP] = chopDef(2);
    p.voices = 2; p.velDrive = 4;
    p.mw.cutOct = 1; p.mw.chopX2 = true;
    extras(p, 0.7f, 0.35f, C_PATCH);
    v.push_back(p);

    // 41. TORCH LEAD: a singing five-saw solo that feeds back on long notes
    p = leadBase();
    p.name = "TORCH LEAD"; p.tag = "SINGING SAW SOLO, FEEDS BACK";
    p.o1 = osc(OSC_SAW); p.o1.uni = 5; p.o1.uniCents = 9; p.o1.spread = 0.4f;
    p.o2 = osc(OSC_SAW, -12, 0, -9);
    p.preDb = 12;
    p.glideMs = 60;
    p.flt = FLT_LP24; p.fc = 2400; p.res = 0.3f; p.key = 0.7f; p.envOct = 1;
    p.fenv = {0.002f, 0.3f, 0.4f, 0.2f};
    p.humpDb = 6; p.humpHz = 1000;
    p.fuzzDb = 32; p.tubeDb = 30; p.blend = 0.4f;
    p.fbr = FBR_HOWL; p.howlH = 2; p.howlGmax = 1.2f; p.howlDb = -11;
    p.comp = 0.8f; p.compPost = true;
    p.echoBeats = 0.75f; p.echoFb = 0.35f; p.echoMix = 0.2f; p.plate = 0.15f; p.rt60 = 2.6f;
    p.aenv = {0.004f, 0.3f, 1.0f, 0.3f};
    p.lfoFadeMs = 350; p.lfoVib = 14;
    p.mw.vibCents = 45; p.mw.howlG = 0.15f;
    extras(p, 0.5f, 0.25f, C_OPEN);
    v.push_back(p);

    // 42. CLEAN MENACE (poly 6): the quiet part before the drop
    p = Patch{};
    p.name = "CLEAN MENACE"; p.cat = "PAD"; p.tag = "COLD CLEAN PART BEFORE THE DROP";
    p.o1 = pulsr(0.9f); p.o2 = osc(OSC_SINE, 12, 3, -8);
    p.preDb = 3;
    p.flt = FLT_LP24; p.fc = 2600; p.res = 0.25f; p.key = 0.5f; p.envOct = 2;
    p.fenv = {0.0005f, 0.25f, 0.2f, 0.3f}; p.velFenvLo = 0.4f; p.velFenvHi = 1.3f;
    p.aenv = {0.001f, 2.2f, 0.15f, 0.5f};
    p.hpf = 90; p.fuzzDb = 0; p.tubeDb = 9; p.blend = 0; p.velDrive = 6;
    p.phOn = true; p.phHz = 0.15f; p.phDepth = 0.7f; p.phFb = 0.35f;
    p.comp = 0.35f; p.dipDb = 2; p.shelfDb = 7;
    p.echoBeats = 0.75f; p.echoFb = 0.4f; p.echoMix = 0.22f; p.echoPing = true; p.plate = 0.2f; p.rt60 = 3.5f;
    p.voices = 6; p.velAmp = 0.5f;
    p.mw.driveDb = 18; p.mw.cutOct = 1;
    extras(p, 1.0f, 0.0f, C_OPEN);
    v.push_back(p);

    // 43. CATHEDRAL (poly 6): slow dark voices in a very large room
    p = Patch{};
    p.name = "CATHEDRAL"; p.cat = "PAD"; p.tag = "DARK CHOIR IN A HUGE ROOM";
    p.o1 = osc(OSC_SAW); p.o1.uni = 3; p.o1.uniCents = 9; p.o1.spread = 0.8f;
    p.o2 = osc(OSC_PULSE, -12, 5, -9); p.o2.pw = 0.35f;
    p.nz[0] = noise(NZ_WHITE, -26);
    p.preDb = 6;
    p.flt = FLT_FORMANT; p.demon = 0.7f; p.vowel = 0.4f;
    p.lfoShape = SH_SMOOTH; p.lfoHz = 0.18f; p.lfoMorph = 1.3f;
    p.fenv = {0.8f, 2.0f, 0.5f, 1.5f}; p.fenvDemon = -0.12f;
    p.aenv = {0.6f, 0.5f, 1.0f, 2.6f};
    p.hpf = 70; p.humpDb = 6; p.humpHz = 2200; p.shelfDb = 5;
    p.fuzzDb = 0; p.tubeDb = 10; p.blend = 0;
    p.phOn = true; p.phHz = 0.06f; p.phDepth = 0.5f; p.phFb = 0.3f;
    p.comp = 0.6f;
    p.plate = 0.45f; p.rt60 = 6; p.echoBeats = 1.5f; p.echoFb = 0.35f; p.echoMix = 0.1f;
    p.voices = 6; p.randomPhase = true; p.velAmp = 0.4f;
    p.mw.driveDb = 14; p.mw.vowel = 2;
    extras(p, 0.0f, 0.0f, C_PATCH);
    v.push_back(p);

    // 44. ALARM GRID: a two-tone alarm locked to a gate, out of a wall speaker
    p = Patch{};
    p.name = "ALARM GRID"; p.cat = "FX"; p.tag = "TWO-TONE ALARM ON A 16TH GRID";
    p.o1 = osc(OSC_PULSE); p.o1.pw = 0.3f; p.o2 = osc(OSC_SINE, 7, 11, -2);
    p.ring = 0.45f;
    p.lfoShape = SH_SQR; p.lfoBeats = 1; p.lfoPitchSt = 3;
    p.flt = FLT_BP; p.fc = 2300; p.res = 0.35f; p.key = 0.6f;
    p.vmode = VM_LEGATO; p.voices = 1; p.glideMs = 20; p.pbRange = 12; p.hpf = 200;
    p.fuzzDb = 34; p.tubeDb = 24; p.blend = 0.6f;
    p.crushBits = 7; p.crushHz = 9000; p.crushMix = 0.35f;
    p.echoBeats = 0.75f; p.echoFb = 0.45f; p.echoMix = 0.22f; p.echoSatDb = 12; p.echoPing = true; p.plate = 0.12f; p.rt60 = 3;
    p.comp = 0.7f;
    p.aenv = {0.002f, 0.3f, 1.0f, 0.12f};
    p.chopPattern = pat("x.x.xxx.x.x.xx.x"); p.chopOwn = true;
    p.def[D_CHOP] = chopDef(4);
    p.mw.lfoRateMul = 4; p.mw.o2St = 6;
    extras(p, 0.5f, 0.2f, C_RADIO);
    v.push_back(p);

    // ================================================================ hidden debug sine (tests)
    p = Patch{};
    p.name = "DEBUG SINE"; p.cat = "TEST";
    p.o1 = osc(OSC_SINE);
    p.aenv = {0.0005f, 0.3f, 1.0f, 0.005f};
    p.chainOn = false; p.velAmp = 0;
    p.def[D_SPACE] = 0.5f;
    v.push_back(p);

    // calibration (measured by the test: --calib)
    struct Cal { const char* name; float inTrim, trim, driveLo, driveHi, compRest; };
    static const Cal kCal[] = {
#include "hellforge_calib.inc"
    };
    for (Patch& q : v)
        for (const Cal& c : kCal)
            if (!std::strcmp(c.name, q.name)) { q.inTrimDb = c.inTrim; q.trimDb = c.trim; q.driveLoDb = c.driveLo; q.driveHiDb = c.driveHi; q.compRestDb = c.compRest; }

    // patches with a wide image of their own (spread unison, ping-pong echo, a big room) keep more of it at the bottom of
    // DOUBLE, or the first step of the knob would make them narrower. Measured over single notes,
    // fifths, four-note chords and riffs: on average as wide as with DOUBLE off (fix.double-wide)
    static const struct { const char* name; float side; } kWide[] = {
        {"SAWBLADE", 0.7f}, {"TEAR BASS", 0.6f}, {"DISSONANCE", 0.6f}, {"ANVIL", 0.87f}, {"TEAR RISER", 0.65f}, {"HELL CHOIR", 0.8f},
        {"DREAD DRONE", 0.65f}, {"BRAAM GATE", 0.7f}, {"CLEAN MENACE", 0.87f}, {"CATHEDRAL", 0.95f}};
    for (Patch& q : v)
        for (const auto& w : kWide) if (!std::strcmp(w.name, q.name)) q.doubleSide = w.side;

    // 7-character names for the host's parameter display (VST2 effGetParamDisplay keeps 7 + NUL)
    static const char* const kShort[][2] = {
        {"FORGE RIFF", "FORGRIF"}, {"TAPE CHUG", "TAPCHUG"}, {"NINE STRING", "9STRING"}, {"SAWBLADE", "SAWBLDE"},
        {"MOTORPEDAL", "MOTRPDL"}, {"IRON PULSE", "IRNPULS"}, {"RED BASS", "REDBASS"}, {"MIC FEEDBACK", "MICFDBK"},
        {"RED LEAD", "REDLEAD"}, {"HOWL LEAD", "HOWLLED"}, {"RING SCREECH", "RINGSCR"}, {"SYNC RIPPER", "SYNCRIP"},
        {"DEMON SNARL", "DEMONSN"}, {"FM GRINDER", "FMGRIND"}, {"WOBBLE JAW", "WOBLJAW"}, {"TEAR BASS", "TEARBAS"},
        {"SUB NOISE", "SUBNOIS"}, {"DISSONANCE", "DISSONC"}, {"HELL HORN", "HELHORN"}, {"WAR DRUM", "WARDRUM"},
        {"GLITCHER", "GLITCHR"}, {"PITCH DIVE", "PTCHDIV"}, {"TEAR RISER", "TEARRSR"}, {"SHREDDER", "SHREDDR"},
        {"GATE MACHINE", "GATEMCH"}, {"HELL CHOIR", "HLCHOIR"}, {"DREAD DRONE", "DRDDRON"},
        {"TWIN SAWS", "TWINSAW"}, {"SLUDGE LORD", "SLUDGLD"}, {"PALM MUTE", "PALMMUT"}, {"DROP GATE", "DROPGAT"},
        {"CLEAN MENACE", "CLNMENC"}, {"808 INFERNO", "808INFR"}, {"REESE WAR", "REESWAR"}, {"NEURO SNAP", "NEUROSN"},
        {"BRAAM GATE", "BRAAMGT"}, {"TORCH LEAD", "TORCHLD"}, {"CATHEDRAL", "CATHDRL"}, {"ALARM GRID", "ALRMGRD"}, {"DEBUG SINE", "DBGSINE"}};
    for (Patch& q : v) {
        q.shortName = q.name;
        for (const auto& kv : kShort) if (std::string(kv[0]) == q.name) q.shortName = kv[1];
    }
    return v;
}

const std::vector<Patch>& table() {
    static const std::vector<Patch> t = build();
    return t;
}

} // namespace

int numPatches() { return (int)table().size() - 1; }
const Patch& patch(int i) {
    const auto& t = table();
    if (i < 0) i = 0;
    if (i >= (int)t.size()) i = (int)t.size() - 1;
    return t[(size_t)i];
}
int subFocusedCount() {
    int n = 0;
    for (int i = 0; i < numPatches(); ++i) if (patch(i).subOn || patch(i).def[4] > 0.0f) ++n;
    return n;
}

} // namespace hf
