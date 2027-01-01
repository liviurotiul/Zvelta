// Epoch factory patches (selector order = program index). The first 24 are
// from 1.0, 28 were added in v2; trims are baked from the level test
// (tests/epoch_test.cpp prints suggestions).
#include "epoch_patches.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>

namespace epoch {
namespace {

enum { L_SINE = 0, L_TRI, L_SAWUP, L_SAWDN, L_SQR, L_SH, L_SMOOTH };

void setAcc(Patch& x, std::initializer_list<float> pattern) {
    const int n = (int)pattern.size();
    for (int k = 0; k < 16; ++k) x.acc[k] = *(pattern.begin() + (k % n));
}

void makeModern(Patch* p);
void makeClassic(Patch* p);
void addNew(Patch* p);

struct Table {
    Patch p[kNumPatches];     // [0..51] as in version 1.0
    Patch m[kNumPatches];     // the same with the repairs of ERA = MODERN
    Patch t[TP_COUNT];
    Table() {
        int i = 0;
        // ================================================================== PAD
        { Patch& x = p[i++];   // Horizon (default)
            x.name = "Horizon"; x.cat = "PAD"; x.hint = "CHORDS C2-C4"; x.mwText = "VIBRATO + OPEN";
            x.a.type = Osc::SS7; x.a.detune = 0.35f; x.a.mix = 0.55f; x.a.spread = 0.8f; x.a.hpF0 = true;
            x.b.type = Osc::Saw; x.b.semi = 12; x.b.db = -12;
            x.subOct = -1; x.noise = 2; x.noiseDb = -36;
            x.filt = Filt::Lad12; x.cut = 1800; x.reso = 0.15f; x.kt = 0.5f; x.envSt = 12; x.velSt = 10; x.hp1 = 90;
            x.aA = 0.9f; x.aD = 1.5f; x.aS = 0.85f; x.aR = 2.8f;
            x.fA = 1.6f; x.fD = 3.0f; x.fS = 0.4f; x.fR = 3.0f; x.velDb = 6;
            x.lfoShape = L_TRI; x.lfoRate = 0.18f; x.lfoCutSt = 3; x.lfoPitchC = 3;
            x.ens = 0.5f; x.echoBeats = 1.5f; x.echoLp = 4500;
            x.revSize = 1.2f; x.revRt = 7; x.revPre = 0.04f; x.revDamp = 6000; x.revWet = 0.35f; x.revLow = 150;
            x.kSub = 0.55f; x.kShm = 0.29f; x.kEch = 0.24f;
            x.mwVibC = 15; x.mwVibRate = 5.2f; x.mwCutSt = 6;
            x.trimDb = -13.1f; }
        { Patch& x = p[i++];   // Velvet: warm analog-poly pad, PWM + chorus
            x.name = "Velvet"; x.cat = "PAD"; x.hint = "CHORDS C2-C4"; x.mwText = "OPEN + VIBRATO";
            x.a.type = Osc::Saw2; x.a.detune = 9; x.a.spread = 0.5f;
            x.b.type = Osc::Pulse; x.b.pw = 0.40f; x.b.cents = 5; x.b.db = -3;
            x.pwmRate = 0.4f; x.pwmDepth = 0.25f;
            x.filt = Filt::Lad24; x.cut = 650; x.reso = 0.2f; x.kt = 0.5f; x.envSt = 18; x.velSt = 10; x.hp1 = 100;
            x.fA = 1.2f; x.fD = 2.5f; x.fS = 0.5f; x.fR = 3.0f;
            x.aA = 0.6f; x.aD = 1.5f; x.aS = 0.9f; x.aR = 2.5f; x.velDb = 6; x.driftC = 3;
            x.lfoShape = L_TRI; x.lfoRate = 0.11f; x.lfoCutSt = 3; x.lfoPan = 0.2f;
            x.ens = 0.9f; x.echoBeats = 1.5f; x.echoLp = 3500;
            x.revSize = 1.2f; x.revRt = 6; x.revPre = 0.03f; x.revDamp = 5000; x.revWet = 0.32f; x.revLow = 150;
            x.kEch = 0.20f;
            x.mwCutSt = 12; x.mwVibC = 10; x.mwVibRate = 5;
            x.trimDb = -11.8f; x.toneComp = 0.95f; }
        { Patch& x = p[i++];   // Neon Rain
            x.name = "Neon Rain"; x.cat = "PAD"; x.hint = "PLAY HARD=BRIGHT"; x.mwText = "VIBRATO + OPEN";
            x.a.type = Osc::Saw2; x.a.detune = 6; x.a.spread = 0.4f;
            x.b.type = Osc::Pulse; x.b.pw = 0.45f; x.b.cents = 3; x.b.db = -4;
            x.filt = Filt::Lad24; x.cut = 900; x.reso = 0.25f; x.kt = 0.6f; x.envSt = 30; x.velSt = 18; x.hp1 = 120; x.velEnv = 0.6f;
            x.aA = 0.25f; x.aD = 2.0f; x.aS = 0.8f; x.aR = 3.5f;
            x.fA = 0.6f; x.fD = 2.5f; x.fS = 0.35f; x.fR = 3.5f; x.velDb = 9;
            x.lfoShape = L_TRI; x.lfoRate = 0.15f; x.lfoCutSt = 2.5f;
            x.ens = 0.6f; x.echoBeats = 1.5f; x.echoLp = 3000;
            x.revSize = 1.4f; x.revRt = 10; x.revPre = 0.03f; x.revDamp = 4500; x.revWet = 0.40f; x.revLow = 150;
            x.kEch = 0.44f;
            x.mwVibC = 25; x.mwVibRate = 5.5f; x.mwCutSt = 4;
            x.trimDb = -14.5f; }
        { Patch& x = p[i++];   // Cathedral
            x.name = "Cathedral"; x.cat = "PAD"; x.hint = "SLOW CHORDS"; x.mwText = "FULL STOPS+TONE";
            x.a.type = Osc::Wt; x.a.wt = WT_ORGAN; x.a.morph = 0;
            x.b.type = Osc::Wt; x.b.wt = WT_ORGAN; x.b.semi = 12; x.b.cents = 4; x.b.db = -9;
            x.subOct = -1;
            x.filt = Filt::SvfLp; x.cut = 6000; x.reso = 0.1f; x.kt = 1.0f; x.hp1 = 60;
            x.aA = 0.35f; x.aD = 0.5f; x.aS = 1.0f; x.aR = 1.8f; x.velDb = 3;
            x.lfoShape = L_SINE; x.lfoRate = 0.12f; x.lfoAmpDb = 0.5f; x.lfoMorph = 0.25f; x.driftC = 1.5f;
            x.revSize = 1.5f; x.revRt = 12; x.revPre = 0.06f; x.revDamp = 5000; x.revWet = 0.45f; x.revLow = 120;
            x.kSub = 0.78f; x.kShm = 0.57f;
            x.mwMorph = 1.0f; x.mwCutSt = 6;
            x.trimDb = -24.2f; }
        { Patch& x = p[i++];   // Black Sun: dark pad, octave-down shimmer tail
            x.name = "Black Sun"; x.cat = "PAD"; x.hint = "CHORDS C1-C3"; x.mwText = "OPEN THE DARK";
            x.a.type = Osc::SS7; x.a.detune = 0.25f; x.a.mix = 0.5f; x.a.spread = 0.7f; x.a.hpF0 = true;
            x.b.type = Osc::Wt; x.b.wt = WT_HOLLOW; x.b.cents = 5; x.b.db = -6;
            x.subOct = -1;
            x.filt = Filt::Lad24; x.cut = 600; x.reso = 0.3f; x.kt = 0.35f; x.envSt = 10; x.hp1 = 50;
            x.fA = 3.0f; x.fD = 4.0f; x.fS = 0.6f; x.fR = 4.0f;
            x.aA = 1.8f; x.aD = 2.0f; x.aS = 0.9f; x.aR = 5.0f; x.velDb = 4;
            x.lfoShape = L_SINE; x.lfoRate = 0.04f; x.lfoCutSt = 6;
            x.heatX = 120; x.heatTone = 2500;
            x.revSize = 1.6f; x.revRt = 16; x.revPre = 0.06f; x.revDamp = 2200; x.revWet = 0.45f; x.revLow = 100;
            x.shimSt = -12;
            x.kDrv = 0.33f; x.kSub = 0.60f; x.kShm = 0.50f;
            x.mwCutSt = 18; x.mwReso = 0.15f;
            x.trimDb = -13.3f; }
        // ================================================================== CHOIR
        { Patch& x = p[i++];   // Requiem: big mixed trailer choir on "aah"
            x.name = "Requiem"; x.cat = "CHOIR"; x.hint = "CHORDS C2-C4"; x.mwText = "AAH > EE";
            x.a.type = Osc::SS7; x.a.detune = 0.16f; x.a.mix = 0.5f; x.a.spread = 0;   // formant path is mono
            x.b.type = Osc::Pulse; x.b.pw = 0.30f; x.b.semi = 12; x.b.db = -10;
            x.noise = 2; x.noiseDb = -30; x.noiseBp = 3000; x.noiseQ = 1;
            x.filt = Filt::Formant; x.vowel = 0.62f;
            x.lfoShape = L_SMOOTH; x.lfoRate = 0.3f; x.lfoVowel = 0.06f;
            x.vibRate = 5.0f; x.vibC = 7; x.vibDelay = 0.6f; x.driftC = 4;
            x.aA = 0.8f; x.aD = 1.0f; x.aS = 0.95f; x.aR = 3.0f; x.velDb = 5;
            x.ens = 1.0f;
            x.revSize = 1.4f; x.revRt = 10; x.revPre = 0.04f; x.revDamp = 5000; x.revWet = 0.42f; x.revLow = 180;
            x.kShm = 0.30f;
            x.mwVowel = 0.38f; x.mwCutSt = 3;
            x.trimDb = -15.3f; x.toneComp = -0.9f; }
        { Patch& x = p[i++];   // Ash Choir
            x.name = "Ash Choir"; x.cat = "CHOIR"; x.hint = "CHORDS C2-C4"; x.mwText = "VOWEL OOH > EE";
            x.a.type = Osc::Saw2; x.a.detune = 8;
            x.b.type = Osc::Pulse; x.b.pw = 0.35f; x.b.semi = -12; x.b.db = -6;
            x.filt = Filt::Formant; x.vowel = 0.165f;
            x.lfoShape = L_SINE; x.lfoRate = 0.07f; x.lfoVowel = 0.165f;
            x.vibRate = 4.8f; x.vibC = 6; x.vibDelay = 0.8f;
            x.aA = 1.2f; x.aD = 1.0f; x.aS = 0.9f; x.aR = 3.5f; x.velDb = 4;
            x.ens = 0.8f;
            x.revSize = 1.3f; x.revRt = 9; x.revPre = 0.05f; x.revDamp = 5500; x.revWet = 0.40f; x.revLow = 180;
            x.cloud = 0.25f; x.cloudPitch[0] = 1; x.cloudPitch[1] = 2; x.cloudN = 2;
            x.kShm = 0.30f;
            x.mwVowel = 0.67f; x.mwCutSt = 4;
            x.trimDb = -13.8f; }
        { Patch& x = p[i++];   // Seraph: ethereal soprano "ooh" (E3 formant shift x1.22)
            x.name = "Seraph"; x.cat = "CHOIR"; x.hint = "LINES C3-C5"; x.mwText = "OOH > AAH";
            x.a.type = Osc::Saw2; x.a.detune = 6; x.a.spread = 0;
            x.b.type = Osc::Sine; x.b.db = -6;
            x.filt = Filt::Formant; x.vowel = 0.08f; x.fmtShift = 1.22f; x.hp1 = 220;
            x.lfoShape = L_SINE; x.lfoRate = 0.09f; x.lfoVowel = 0.08f;
            x.vibRate = 5.6f; x.vibC = 10; x.vibDelay = 0.9f;
            x.aA = 1.4f; x.aD = 1.0f; x.aS = 0.9f; x.aR = 4.5f; x.velDb = 4;
            x.ens = 0.8f; x.echoBeats = 0.75f; x.echoLp = 6500;   // v2 doc 1/4D: masked by the 14 s hall, ECHO was inaudible
            x.revSize = 1.5f; x.revRt = 14; x.revPre = 0.05f; x.revDamp = 7000; x.revWet = 0.50f; x.revLow = 250;
            x.cloud = 0.35f; x.cloudPitch[0] = 1; x.cloudPitch[1] = 2; x.cloudN = 2;
            x.kShm = 0.50f; x.kEch = 0.30f;
            x.mwVowel = 0.5f; x.mwCloud = 0.3f;
            x.trimDb = -17.2f; x.toneComp = -0.9f; }
        { Patch& x = p[i++];   // Dark Monks: low male chant with a throat undertone (E3 x0.84)
            x.name = "Dark Monks"; x.cat = "CHOIR"; x.hint = "UNISON A0-C2"; x.mwText = "OPEN + GRIT";
            x.a.type = Osc::Saw2; x.a.detune = 5;
            x.b.type = Osc::Pulse; x.b.pw = 0.5f; x.b.semi = -12; x.b.db = -6;
            x.subOct = -1; x.voiceDriveDb = 4;
            x.filt = Filt::Formant; x.vowel = 0.20f; x.fmtShift = 0.84f;
            x.lfoShape = L_SINE; x.lfoRate = 0.06f; x.lfoVowel = 0.10f;
            x.vibRate = 4.2f; x.vibC = 4; x.vibDelay = 1.0f;
            x.aA = 1.0f; x.aD = 1.0f; x.aS = 1.0f; x.aR = 3.5f; x.velDb = 4;
            x.heatX = 150; x.heatTone = 3000;
            x.ens = 0.7f;
            x.revSize = 1.5f; x.revRt = 12; x.revPre = 0.05f; x.revDamp = 3500; x.revWet = 0.40f; x.revLow = 120;
            x.shimSt = -12;
            x.kDrv = 0.33f; x.kSub = 0.50f; x.kShm = 0.30f;
            x.mwVowel = 0.40f; x.mwHeatDb = 6;
            x.trimDb = -8.8f; }
        // ================================================================== STRINGS
        { Patch& x = p[i++];   // Ice Strings
            x.name = "Ice Strings"; x.cat = "STRINGS"; x.hint = "CHORDS C2-C5"; x.mwText = "VIBRATO + OPEN";
            x.a.type = Osc::Saw2; x.a.detune = 3;
            x.b.type = Osc::Saw; x.b.semi = 12; x.b.db = -6;
            x.filt = Filt::SvfLp; x.cut = 4800; x.reso = 0.05f; x.kt = 0.5f; x.hp1 = 140;
            x.aA = 0.45f; x.aD = 0.6f; x.aS = 1; x.aR = 1.4f; x.velDb = 4;
            x.lfoShape = L_TRI; x.lfoRate = 0.2f; x.lfoCutSt = 2; x.lfoPitchC = 3;
            x.ens = 1.0f;
            x.revSize = 1.3f; x.revRt = 6; x.revPre = 0.03f; x.revDamp = 5000; x.revWet = 0.35f; x.revLow = 160;
            x.kShm = 0.17f;
            x.mwVibC = 12; x.mwVibRate = 5.8f; x.mwCutSt = 12;
            x.trimDb = -13.8f; }
        { Patch& x = p[i++];   // Crescendo: string swell that ends bright and loud
            x.name = "Crescendo"; x.cat = "STRINGS"; x.hint = "SWELL C2-C5"; x.mwText = "MORE BITE";
            x.a.type = Osc::SS7; x.a.detune = 0.18f; x.a.mix = 0.45f; x.a.spread = 0.7f; x.a.hpF0 = true;
            x.b.type = Osc::Saw; x.b.semi = 12; x.b.db = -9;
            x.filt = Filt::Lad12; x.cut = 450; x.reso = 0.1f; x.kt = 0.6f; x.envSt = 30; x.velSt = 8;
            x.fA = 3.0f; x.fD = 1.0f; x.fS = 1.0f; x.fR = 2.0f;
            x.aA = 2.4f; x.aD = 0.5f; x.aS = 1.0f; x.aR = 2.0f; x.velDb = 4;
            x.vibRate = 5.5f; x.vibC = 8; x.vibDelay = 1.6f;
            x.ens = 0.8f;
            x.heatX = 200; x.heatTone = 6000;
            x.revSize = 1.4f; x.revRt = 8; x.revPre = 0.03f; x.revDamp = 5000; x.revWet = 0.38f; x.revLow = 160;
            x.kDrv = 0.33f; x.kShm = 0.20f;
            x.mwCutSt = 10; x.mwHeatDb = 8;
            x.trimDb = -14.1f; }
        { Patch& x = p[i++];   // Tremolo: tempo-synced 1/32 tremolo section
            x.name = "Tremolo"; x.cat = "STRINGS"; x.hint = "CHORDS 1/32 TREM"; x.mwText = "PIANO > FORTE";
            x.a.type = Osc::SS7; x.a.detune = 0.20f; x.a.mix = 0.45f; x.a.spread = 0.6f;
            x.b.type = Osc::Saw; x.b.semi = 12; x.b.db = -8;
            x.filt = Filt::Lad12; x.cut = 2200; x.reso = 0.05f; x.kt = 0.7f; x.envSt = 8; x.velSt = 10; x.hp1 = 130;
            x.fA = 0.3f; x.fD = 1.0f; x.fS = 0.7f; x.fR = 1.0f;
            x.gate = true; x.gateBeats = 0.125f;
            setAcc(x, {1, 0.8f});
            x.gateTau = 0.022f; x.gateDepth = 0.86f; x.gateCutSt = 6; x.gateCutTau = 0.025f;   // v2 doc 0.030 / 0.55: only ~3 dB of bowing under the reverb
            x.aA = 0.15f; x.aD = 0.5f; x.aS = 1.0f; x.aR = 0.6f; x.velDb = 6;
            x.lfoShape = L_SMOOTH; x.lfoRate = 0.4f; x.lfoPitchC = 4;
            x.ens = 0.8f;
            x.revSize = 1.3f; x.revRt = 5; x.revPre = 0.025f; x.revDamp = 5000; x.revWet = 0.32f; x.revLow = 160;
            x.mwCutSt = 12;
            x.trimDb = -6.9f; }
        { Patch& x = p[i++];   // Flautando: high airy harmonics with a halo
            x.name = "Flautando"; x.cat = "STRINGS"; x.hint = "HIGH C4-C6"; x.mwText = "MORE HALO";
            x.a.type = Osc::Saw2; x.a.detune = 4; x.a.spread = 0.7f;
            x.b.type = Osc::Sine; x.b.semi = 12; x.b.db = -6;
            x.noise = 2; x.noiseDb = -32; x.noiseLp = 8000;
            x.filt = Filt::SvfLp; x.cut = 2800; x.kt = 0.4f; x.hp1 = 400;
            x.vibRate = 5.8f; x.vibC = 8; x.vibDelay = 0.4f;
            x.aA = 1.2f; x.aD = 1.0f; x.aS = 1.0f; x.aR = 3.0f; x.velDb = 4;
            x.lfoShape = L_SINE; x.lfoRate = 0.15f; x.lfoAmpDb = 1;
            x.ens = 1.0f; x.echoBeats = 0.75f; x.echoLp = 6000;
            x.revSize = 1.5f; x.revRt = 12; x.revPre = 0.04f; x.revDamp = 7000; x.revWet = 0.48f; x.revLow = 300;
            x.cloud = 0.25f; x.cloudPitch[0] = 2; x.cloudPitch[1] = 2; x.cloudN = 2;
            x.kShm = 0.50f;
            x.mwShim = 0.15f; x.mwCutSt = 6;
            x.trimDb = -18.5f; x.toneComp = 1.1f; }
        { Patch& x = p[i++];   // Spiccato
            x.name = "Spiccato"; x.cat = "STRINGS"; x.hint = "16TH OSTINATO"; x.mwText = "LONGER NOTES";
            x.a.type = Osc::SS7; x.a.detune = 0.18f; x.a.mix = 0.4f; x.a.spread = 0.3f;
            x.b.type = Osc::Saw; x.b.semi = -12; x.b.db = -12;
            x.filt = Filt::Lad12; x.cut = 1700; x.kt = 0.8f; x.envSt = 15; x.velSt = 14; x.hp1 = 110;
            x.fA = 0.002f; x.fD = 0.26f; x.fS = 0; x.fR = 0.15f;
            x.aA = 0.008f; x.aD = 0.70f; x.aS = 0; x.aR = 0.2f; x.velDb = 10;
            x.lfoShape = L_SINE; x.lfoRate = 5.0f; x.lfoPitchC = 9; x.lfoCutSt = 4;
            x.ens = 0.7f;
            x.revSize = 1.1f; x.revRt = 3.5f; x.revPre = 0.02f; x.revDamp = 5000; x.revWet = 0.25f; x.revLow = 180;
            x.mwDecMul = 3; x.mwRelMul = 3;
            x.trimDb = -3.0f; x.toneComp = 1.5f; }
        { Patch& x = p[i++];   // Shriek: horror high-string tension stab
            x.name = "Shriek"; x.cat = "STRINGS"; x.hint = "STABS C4-C6"; x.mwText = "FRENZY";
            x.a.type = Osc::SS7; x.a.detune = 0.35f; x.a.mix = 0.55f; x.a.spread = 0.6f;
            x.b.type = Osc::Saw; x.b.semi = 1; x.b.db = -3;
            x.voiceDriveDb = 6;
            x.filt = Filt::Lad12; x.cut = 2400; x.reso = 0.15f; x.kt = 0.5f; x.envSt = 18; x.velSt = 14; x.velEnv = 0.5f; x.hp1 = 300;
            x.fA = 0.002f; x.fD = 0.25f; x.fS = 0.3f; x.fR = 0.4f;
            x.aA = 0.003f; x.aD = 0.5f; x.aS = 0.25f; x.aR = 0.45f; x.velDb = 12;
            x.scoopSt = 0.7f; x.scoopT = 0.025f; x.velScoop = 0.5f; x.sagSt = -2; x.sagT = 0.7f;
            x.lfoShape = L_SINE; x.lfoRate = 6.5f; x.lfoPitchC = 18;
            x.heatX = 250; x.heatTone = 6000;
            x.revSize = 1.3f; x.revRt = 5; x.revPre = 0.01f; x.revDamp = 6000; x.revWet = 0.30f; x.revLow = 250;
            x.kDrv = 0.47f;
            x.mwVibC = 40; x.mwVibRate = 8;
            x.trimDb = -5.5f; }
        // ================================================================== BRASS
        { Patch& x = p[i++];   // Braam
            x.name = "Braam"; x.cat = "BRASS"; x.hint = "C1+C2 HOLD 2S"; x.mwText = "HEAT + BITE";
            x.a.type = Osc::SS7; x.a.detune = 0.22f; x.a.mix = 0.45f; x.a.spread = 0.5f;
            x.b.type = Osc::Saw; x.b.semi = -12; x.b.db = -9;
            x.subOct = -1;
            x.filt = Filt::Lad24; x.cut = 350; x.reso = 0.3f; x.kt = 0.4f; x.envSt = 40; x.velEnv = 0.5f;
            x.fA = 0.04f; x.fD = 1.8f; x.fS = 0.45f; x.fR = 1.5f;
            x.aA = 0.015f; x.aD = 2.0f; x.aS = 0.8f; x.aR = 1.6f; x.velDb = 12;
            x.scoopSt = -0.5f; x.scoopT = 0.06f; x.sagSt = -1.0f; x.sagT = 3.0f;
            x.lfoShape = L_TRI; x.lfoRate = 0.25f; x.lfoCutSt = 2; x.lfoPitchC = 5;
            x.heatX = 120; x.heatTone = 5000;
            x.revSize = 1.4f; x.revRt = 6; x.revPre = 0.03f; x.revDamp = 4000; x.revWet = 0.30f; x.revLow = 200;
            x.bend = 12;
            x.kDrv = 0.78f; x.kSub = 0.62f; x.panSpread = 0;
            x.mwHeatDb = 12; x.mwFenvSt = 12;
            x.trimDb = -8.6f; x.toneComp = 0.7f; }
        { Patch& x = p[i++];   // Braam Stab: short braam on the downbeat
            x.name = "Braam Stab"; x.cat = "BRASS"; x.hint = "C1+C2 STABS"; x.mwText = "HEAT + BITE";
            x.a.type = Osc::SS7; x.a.detune = 0.22f; x.a.mix = 0.45f; x.a.spread = 0.5f;
            x.b.type = Osc::Saw; x.b.semi = -12; x.b.db = -6;
            x.subOct = -1;
            // v2 doc cut 260 Hz / SUB 0.80 / B -3 dB: the strike was a sub thud, darker than the sustained Braam
            x.filt = Filt::Lad24; x.cut = 800; x.reso = 0.2f; x.kt = 0.4f; x.envSt = 42; x.velEnv = 0.6f;
            x.fA = 0.015f; x.fD = 0.45f; x.fS = 0.15f; x.fR = 0.4f;
            x.aA = 0.005f; x.aD = 1.2f; x.aS = 0; x.aR = 0.8f; x.velDb = 12;
            x.scoopSt = -0.8f; x.scoopT = 0.04f; x.velScoop = 0.5f; x.sagSt = -0.5f; x.sagT = 0.8f;
            x.lfoShape = L_TRI; x.lfoRate = 3.0f; x.lfoPitchC = 6; x.lfoCutSt = 4;   // MOTION: brass flutter (not in the v2 doc)
            x.heatX = 120; x.heatTone = 5000;
            x.revSize = 1.4f; x.revRt = 5; x.revPre = 0.02f; x.revDamp = 4000; x.revWet = 0.32f; x.revLow = 200;
            x.bend = 12;
            x.kDrv = 0.78f; x.kSub = 0.25f; x.panSpread = 0;
            x.mwHeatDb = 8; x.mwFenvSt = 10;
            x.trimDb = -0.9f; x.toneComp = 1.5f; }
        { Patch& x = p[i++];   // Braam Rise: a braam that swells and climbs into the hit
            x.name = "Braam Rise"; x.cat = "BRASS"; x.hint = "START 2 BARS OUT"; x.mwText = "MANUAL POSITION";
            x.a.type = Osc::Saw2; x.a.detune = 12;
            x.b.type = Osc::Pulse; x.b.pw = 0.35f; x.b.semi = -12; x.b.db = -2;
            x.subOct = -1; x.noise = 2; x.noiseDb = -26;
            x.filt = Filt::Lad24; x.cut = 180; x.reso = 0.3f; x.kt = 0.4f;
            x.riser = Riser::Rise; x.riserBars = 2; x.riserPitch = 5; x.riserCutSt = 40; x.riserAmp0 = 0.35f; x.riserAmp1 = 1;
            x.riserTrem = 0; x.riserHeat0 = 6; x.riserHeat1 = 18; x.riserWet = 0.10f;
            x.aA = 0.05f; x.aD = 0.1f; x.aS = 1; x.aR = 1.6f;
            x.heatX = 120; x.heatTone = 4000;
            x.revSize = 1.4f; x.revRt = 7; x.revPre = 0.03f; x.revDamp = 3500; x.revWet = 0.32f; x.revLow = 200;
            x.bend = 12;
            x.kDrv = 0.41f; x.kSub = 0.80f; x.panSpread = 0;
            x.mwRiser = true;
            x.trimDb = -10.9f; }
        { Patch& x = p[i++];   // Leviathan
            x.name = "Leviathan"; x.cat = "BRASS"; x.hint = "C1+C2 HOLD 3S"; x.mwText = "GROWL";
            x.a.type = Osc::Saw2; x.a.detune = 10;
            x.b.type = Osc::Pulse; x.b.pw = 0.3f; x.b.semi = -12; x.b.db = -6;
            x.subOct = -1; x.noise = 2; x.noiseDb = -24;
            x.filt = Filt::Lad24; x.cut = 220; x.reso = 0.3f; x.kt = 0.3f; x.envSt = 34; x.velEnv = 0.4f;
            x.fA = 0.25f; x.fD = 3.0f; x.fS = 0.5f; x.fR = 2.0f;
            x.aA = 0.12f; x.aD = 3.0f; x.aS = 0.85f; x.aR = 2.5f; x.velDb = 10;
            x.sagSt = -2; x.sagT = 4;
            x.lfoShape = L_SINE; x.lfoRate = 0.1f; x.lfoCutSt = 4;
            x.heatX = 120; x.heatTone = 3500;
            x.revSize = 1.5f; x.revRt = 9; x.revPre = 0.04f; x.revDamp = 3000; x.revWet = 0.35f; x.revLow = 200;
            x.bend = 12;
            x.kDrv = 0.88f; x.kSub = 0.70f; x.panSpread = 0;
            x.mwGrowlSt = 4; x.mwGrowlRate = 7;
            x.trimDb = -8.4f; }
        { Patch& x = p[i++];   // Iron Cluster: sustained microtonal cluster braam (E4)
            x.name = "Iron Cluster"; x.cat = "BRASS"; x.hint = "CLUSTERS C1-C3"; x.mwText = "GROWL";
            x.a.type = Osc::Saw2; x.a.detune = 18; x.a.spread = 0.5f;
            x.b.type = Osc::Saw; x.b.cents = 75; x.b.db = -2;
            x.voiceDriveDb = 6;
            x.filt = Filt::Lad24; x.cut = 300; x.reso = 0.35f; x.kt = 0.4f; x.envSt = 30;
            x.fA = 0.4f; x.fD = 3.0f; x.fS = 0.4f; x.fR = 2.0f;
            x.aA = 0.3f; x.aD = 2.0f; x.aS = 0.9f; x.aR = 3.0f; x.velDb = 8;
            x.lfoShape = L_TRI; x.lfoRate = 0.08f; x.lfoPitchC = 12; x.lfoPitchBInv = true; x.lfoCutSt = 4;
            x.sagSt = -1; x.sagT = 5;
            x.heatX = 120; x.heatTone = 3500;
            x.revSize = 1.5f; x.revRt = 10; x.revPre = 0.04f; x.revDamp = 3000; x.revWet = 0.38f; x.revLow = 180;
            x.kDrv = 0.71f; x.kSub = 0.60f;
            x.mwGrowlSt = 5; x.mwGrowlRate = 6;
            x.trimDb = -11.8f; }
        { Patch& x = p[i++];   // Titan Brass
            x.name = "Titan Brass"; x.cat = "BRASS"; x.hint = "CHORD STABS"; x.mwText = "VIBRATO + OPEN";
            x.a.type = Osc::Saw2; x.a.detune = 7; x.a.spread = 0.3f;
            x.b.type = Osc::Pulse; x.b.pw = 0.4f; x.b.semi = -12; x.b.db = -10;
            x.filt = Filt::Lad12; x.cut = 500; x.reso = 0.1f; x.kt = 0.7f; x.envSt = 36; x.velSt = 18;
            x.fA = 0.07f; x.fD = 0.9f; x.fS = 0.55f; x.fR = 0.6f;
            x.aA = 0.05f; x.aD = 1; x.aS = 0.9f; x.aR = 0.5f; x.velDb = 9;
            x.scoopSt = -0.3f; x.scoopT = 0.05f;
            x.lfoShape = L_TRI; x.lfoRate = 0.2f; x.lfoCutSt = 4; x.vibRate = 5.2f; x.vibC = 6; x.vibDelay = 0.5f;
            x.ens = 0.4f;
            x.revSize = 1.2f; x.revRt = 4.5f; x.revPre = 0.025f; x.revDamp = 5000; x.revWet = 0.28f; x.revLow = 150;
            x.kDrv = 0.41f;
            x.mwVibC = 18; x.mwVibRate = 5.5f; x.mwCutSt = 6;
            x.trimDb = -10.7f; }
        // ================================================================== HIT
        { Patch& x = p[i++];   // Impact Boom
            x.name = "Impact Boom"; x.cat = "HIT"; x.hint = "BOOM E0-A0"; x.mwText = "BIGGER DROP";
            x.a.type = Osc::Sine;
            x.b.type = Osc::Wt; x.b.wt = WT_HOLLOW; x.b.db = -12;
            x.subOct = -1;
            x.noise = 1; x.noiseDb = 9; x.noiseAD = true; x.noiseA = 0; x.noiseD = 0.035f; x.noiseLp = 4500;
            x.filt = Filt::Off;
            x.aA = 0.001f; x.aD = 3.5f; x.aS = 0; x.aR = 3.5f; x.velDb = 12;
            x.scoopSt = 24; x.scoopT = 0.045f; x.velScoop = 0.5f;
            x.lfoShape = L_SINE; x.lfoRate = 0.4f; x.lfoPitchC = 25;
            x.heatX = 80; x.heatTone = 5000;
            x.revSize = 1.5f; x.revRt = 8; x.revPre = 0; x.revDamp = 1800; x.revWet = 0.35f; x.revLow = 80;
            x.kDrv = 0.53f; x.panSpread = 0;
            x.mwScoop = 24; x.mwDecMul = 2;
            x.trimDb = -5.5f; x.toneComp = -1.0f; }
        { Patch& x = p[i++];   // Anvil: metallic impact
            x.name = "Anvil"; x.cat = "HIT"; x.hint = "HIT C1-C3"; x.mwText = "LONGER + HARSH";
            x.a.type = Osc::Fm; x.a.fmRatio = 1.414f; x.a.fmI0 = 7; x.a.fmI1 = 0.5f; x.a.fmTau = 0.35f;
            x.a.semi = 24; x.subOct = -3;   // the metal sits 2 octaves over the key (C1 -> 262 Hz carrier), the SUB stays 1 octave under it
            x.b.type = Osc::Sine; x.b.semi = -12; x.b.db = -4;
            x.ring = 0.25f;
            x.noise = 1; x.noiseDb = -8; x.noiseAD = true; x.noiseA = 0; x.noiseD = 0.025f; x.noiseBp = 4000; x.noiseQ = 1;
            x.filt = Filt::SvfLp; x.cut = 9000;
            x.aA = 0.001f; x.aD = 3.0f; x.aS = 0; x.aR = 3.0f; x.velDb = 14;
            x.scoopSt = 12; x.scoopT = 0.015f;
            x.heatX = 200; x.heatTone = 7000;
            x.revSize = 1.5f; x.revRt = 9; x.revPre = 0.01f; x.revDamp = 5000; x.revWet = 0.42f; x.revLow = 200;
            x.kDrv = 0.53f; x.kSub = 0.50f; x.kShm = 0.30f;
            x.mwDecMul = 2; x.mwRelMul = 2; x.mwFmI = 3;
            x.trimDb = -11.6f; }
        { Patch& x = p[i++];   // Sub Drop: falling sine under a hit
            x.name = "Sub Drop"; x.cat = "HIT"; x.hint = "DROP A0-E1"; x.mwText = "MANUAL POSITION";
            x.a.type = Osc::Sine;
            x.b.type = Osc::Sine; x.b.semi = 12; x.b.db = -14;
            x.noise = 1; x.noiseDb = -14; x.noiseAD = true; x.noiseA = 0; x.noiseD = 0.015f; x.noiseLp = 3000;
            x.filt = Filt::Off;
            x.riser = Riser::Fall; x.riserBars = 1; x.riserPitch = -24; x.riserAmp0 = 1; x.riserAmp1 = 0;
            // v2 doc: sustain 1 / R 1.5. As a hit it decays (RELEASE = decay, like Impact Boom), and MOTION wobbles it
            x.aA = 0.002f; x.aD = 1.5f; x.aS = 0; x.aR = 1.0f; x.velDb = 6;
            x.lfoShape = L_SINE; x.lfoRate = 0.4f; x.lfoPitchC = 25;
            x.heatX = 60; x.heatTone = 2000;
            x.revSize = 1.2f; x.revRt = 3; x.revPre = 0; x.revDamp = 1500; x.revWet = 0.15f; x.revLow = 80;
            x.kDrv = 0.41f; x.panSpread = 0;
            x.mwRiser = true;
            x.trimDb = -1.1f; x.toneComp = -1.0f; }
        { Patch& x = p[i++];   // Whoosh: pass-by whoosh / reverse wash into a cut
            x.name = "Whoosh"; x.cat = "HIT"; x.hint = "ANY KEY C2-C5"; x.mwText = "LONGER TAIL";
            x.a.type = Osc::None;
            x.noise = 2; x.noiseDb = 0;
            x.filt = Filt::SvfBp; x.cut = 500; x.q = 2.5f; x.kt = 0.5f; x.hp1 = 150;
            x.riser = Riser::Swell; x.riserBars = 0.5f; x.riserCutSt = 36;
            x.aA = 0.001f; x.aD = 0.6f; x.aS = 0; x.aR = 0.6f; x.velDb = 6;
            x.lfoShape = L_SINE; x.lfoRate = 0.5f; x.lfoPan = 0.8f; x.lfoCutSt = 6;
            x.echoBeats = 0.5f; x.echoLp = 5000;
            x.revSize = 1.2f; x.revRt = 3; x.revPre = 0; x.revDamp = 7000; x.revWet = 0.25f; x.revLow = 300;
            x.kEch = 0.25f;
            x.mwSustain = 0.6f;
            x.trimDb = -3.5f; }
        // ================================================================== RISER (ATTACK = length)
        { Patch& x = p[i++];   // Rise Up
            x.name = "Rise Up"; x.cat = "RISER"; x.hint = "START 4 BARS OUT"; x.mwText = "MANUAL POSITION";
            x.a.type = Osc::SS7; x.a.detune = 0.4f; x.a.mix = 0.5f; x.a.spread = 0.6f;
            x.noise = 1; x.noiseDb = -6;
            x.filt = Filt::SvfLp; x.cut = 200; x.reso = 0.1f;
            x.riser = Riser::Rise; x.riserBars = 4; x.riserPitch = 12; x.riserCutSt = 55; x.riserAmp0 = 0.25f;
            x.riserAmp1 = 1; x.riserTrem = 0.6f; x.riserHeat0 = 4; x.riserHeat1 = 14; x.riserWet = 0.15f;
            x.aA = 0.01f; x.aD = 0.1f; x.aS = 1; x.aR = 3.0f; x.velDb = 3;
            x.lfoShape = L_SINE; x.lfoRate = 0.3f; x.lfoPitchC = 8;
            x.revSize = 1.4f; x.revRt = 8; x.revPre = 0.02f; x.revDamp = 6000; x.revWet = 0.30f; x.revLow = 200;
            x.kDrv = 0.33f;
            x.mwRiser = true;
            x.trimDb = -12.4f; x.toneComp = 3.0f; }
        { Patch& x = p[i++];   // Endless Rise
            x.name = "Endless Rise"; x.cat = "RISER"; x.hint = "HOLD ONE NOTE"; x.mwText = "FASTER RISE";
            x.a.type = Osc::Shepard;
            x.filt = Filt::Off;
            x.riser = Riser::Shepard; x.riserBars = 4;
            x.aA = 2; x.aD = 1; x.aS = 1; x.aR = 4; x.velDb = 3;
            x.lfoShape = L_SINE; x.lfoRate = 0.1f; x.lfoPan = 0.6f; x.lfoAmpDb = 1.5f;
            x.revSize = 1.5f; x.revRt = 10; x.revPre = 0; x.revDamp = 6000; x.revWet = 0.40f; x.revLow = 200;
            x.kShm = 0.36f;
            x.mwSpeed = 4;
            x.trimDb = -14.0f; }
        { Patch& x = p[i++];   // Endless Fall: Shepard tone that falls forever (E2)
            x.name = "Endless Fall"; x.cat = "RISER"; x.hint = "HOLD ONE NOTE"; x.mwText = "FASTER FALL";
            x.a.type = Osc::Shepard;
            x.filt = Filt::SvfLp; x.cut = 5000;
            x.riser = Riser::Shepard; x.riserBars = 4; x.shepDir = -1;
            x.aA = 2; x.aD = 1; x.aS = 1; x.aR = 4; x.velDb = 3;
            x.lfoShape = L_SINE; x.lfoRate = 0.1f; x.lfoPan = 0.6f; x.lfoAmpDb = 1.5f;   // as Endless Rise
            x.revSize = 1.5f; x.revRt = 10; x.revPre = 0; x.revDamp = 5000; x.revWet = 0.40f; x.revLow = 200;
            x.shimSt = -12;
            x.kShm = 0.36f;
            x.mwSpeed = 4;
            x.trimDb = -13.8f; }
        { Patch& x = p[i++];   // Downfall
            x.name = "Downfall"; x.cat = "RISER"; x.hint = "2 BAR DROP"; x.mwText = "MANUAL POSITION";
            x.a.type = Osc::SS7; x.a.detune = 0.4f; x.a.mix = 0.5f; x.a.spread = 0.6f;
            x.noise = 1; x.noiseDb = -8;
            x.filt = Filt::SvfLp; x.cut = 12000; x.reso = 0.1f;
            x.riser = Riser::Fall; x.riserBars = 2; x.riserPitch = -24; x.riserCutSt = -75.9f;
            x.riserAmp0 = 1; x.riserAmp1 = 0.3f;
            x.aA = 0.003f; x.aD = 0.1f; x.aS = 1; x.aR = 2.5f; x.velDb = 3;
            x.lfoShape = L_SINE; x.lfoRate = 0.5f; x.lfoPitchC = 30; x.lfoCutSt = 6; x.lfoAmpDb = 2;
            x.revSize = 1.4f; x.revRt = 9; x.revPre = 0; x.revDamp = 5000; x.revWet = 0.40f; x.revLow = 150;
            x.mwRiser = true;
            x.trimDb = -11.9f; }
        { Patch& x = p[i++];   // Fury Swell
            x.name = "Fury Swell"; x.cat = "RISER"; x.hint = "START 1 BAR OUT"; x.mwText = "HOLD AFTER PEAK";
            x.a.type = Osc::SS7; x.a.detune = 0.3f; x.a.mix = 0.5f; x.a.spread = 0.4f;
            x.noise = 1; x.noiseDb = -10;
            x.subOct = -1;
            x.filt = Filt::Lad24; x.cut = 300; x.reso = 0.2f;
            x.riser = Riser::Swell; x.riserBars = 1; x.riserCutSt = 56.8f;
            x.aA = 0.001f; x.aD = 0.04f; x.aS = 0; x.aR = 0.04f; x.velDb = 3;
            x.lfoShape = L_SINE; x.lfoRate = 6.0f; x.lfoPitchC = 8; x.lfoCutSt = 5;
            x.heatX = 120; x.heatTone = 5000;
            x.revSize = 0.9f; x.revRt = 2; x.revPre = 0; x.revDamp = 5000; x.revWet = 0.15f; x.revLow = 200;
            x.kDrv = 0.71f; x.kSub = 0.70f;
            x.mwSustain = 1;
            x.trimDb = -8.7f; }
        // ================================================================== DRONE
        { Patch& x = p[i++];   // Abyss
            x.name = "Abyss"; x.cat = "DRONE"; x.hint = "DRONE E0-E1"; x.mwText = "OPEN THE ABYSS";
            x.a.type = Osc::Saw2; x.a.detune = 4;
            x.b.type = Osc::Saw; x.b.semi = 7; x.b.db = -6;
            x.subOct = -1;
            x.filt = Filt::Lad24; x.cut = 280; x.reso = 0.45f; x.kt = 0.3f; x.voiceDriveDb = 6;
            x.aA = 2.5f; x.aD = 1; x.aS = 1; x.aR = 6; x.velDb = 3;
            x.lfoShape = L_SINE; x.lfoRate = 0.05f; x.lfoCutSt = 10;
            x.heatX = 120; x.heatTone = 3000;
            x.revSize = 1.4f; x.revRt = 15; x.revPre = 0; x.revDamp = 2500; x.revWet = 0.35f; x.revLow = 150;
            x.kDrv = 0.41f; x.kSub = 0.89f; x.panSpread = 0;
            x.mwCutSt = 24; x.mwReso = 0.2f;
            x.trimDb = -15.0f; x.toneComp = 0.7f; }
        { Patch& x = p[i++];   // Throat
            x.name = "Throat"; x.cat = "DRONE"; x.hint = "DRONE E0-E2"; x.mwText = "FASTER + HEAT";
            x.a.type = Osc::Pulse; x.a.pw = 0.5f;
            x.b.type = Osc::Saw; x.b.semi = -12;
            x.ring = 0.4f;
            x.filt = Filt::SvfBp; x.cut = 600; x.q = 4; x.kt = 0.5f; x.voiceDriveDb = 12;
            x.lfoShape = L_SINE; x.lfoRate = 0.09f; x.lfoCutSt = 18;
            x.pwmRate = 0.3f; x.pwmDepth = 0.35f;
            x.aA = 1.8f; x.aD = 1; x.aS = 1; x.aR = 5;
            x.heatX = 120; x.heatTone = 3500;
            x.echoBeats = 2.0f; x.echoLp = 3500;
            x.revSize = 1.2f; x.revRt = 9; x.revPre = 0.02f; x.revDamp = 3000; x.revWet = 0.30f; x.revLow = 180;
            x.kDrv = 0.62f; x.kEch = 0.24f;
            x.mwLfoRate = 6.7f; x.mwHeatDb = 6;
            x.trimDb = -12.6f; }
        { Patch& x = p[i++];   // Dread: horror cluster drone, counter-moving layers (E4)
            x.name = "Dread"; x.cat = "DRONE"; x.hint = "LOW NOTES C1-C2"; x.mwText = "PANIC";
            x.a.type = Osc::Saw2; x.a.detune = 25;
            x.b.type = Osc::Pulse; x.b.pw = 0.2f; x.b.semi = 1; x.b.db = -4;
            x.ring = 0.35f;
            x.noise = 2; x.noiseDb = -28; x.noiseBp = 900; x.noiseQ = 3;
            x.filt = Filt::Lad24; x.cut = 500; x.reso = 0.55f; x.kt = 0.3f; x.voiceDriveDb = 8;
            x.lfoShape = L_SMOOTH; x.lfoRate = 0.13f; x.lfoPitchC = 30; x.lfoPitchBInv = true; x.lfoCutSt = 8;
            x.aA = 3.0f; x.aD = 1; x.aS = 1; x.aR = 7; x.velDb = 2;
            x.heatX = 120; x.heatTone = 3000;
            x.echoBeats = 2.0f; x.echoLp = 3000;
            x.revSize = 1.6f; x.revRt = 18; x.revPre = 0.06f; x.revDamp = 2500; x.revWet = 0.45f; x.revLow = 150;
            x.kDrv = 0.53f; x.kSub = 0.50f; x.kEch = 0.20f;
            x.mwLfoRate = 6; x.mwReso = 0.25f;
            x.trimDb = -14.8f; x.toneComp = 1.0f; }
        { Patch& x = p[i++];   // Reactor: industrial machine hum with a tempo-locked throb
            x.name = "Reactor"; x.cat = "DRONE"; x.hint = "DRONE E0-E2"; x.mwText = "OVERLOAD";
            x.a.type = Osc::Pulse; x.a.pw = 0.12f;
            x.b.type = Osc::Sine; x.b.semi = 19; x.b.cents = 17;
            x.ring = 0.5f;
            x.noise = 1; x.noiseDb = -4; x.noiseBp = 3200; x.noiseQ = 4;   // v2 doc: -20 dB, BP q 2 / kt 60 %, gate depth 0.35: hiss and throb were inaudible
            x.filt = Filt::SvfBp; x.cut = 700; x.q = 1.0f; x.kt = 0.3f; x.voiceDriveDb = 5;   // v2 doc 10 dB: DRIVE then also changed the level (5 with the deeper v2.1 gate)
            x.gate = true; x.gateBeats = 0.5f;
            setAcc(x, {1, 0.4f, 0.7f, 0.4f});
            x.gateTau = 0.09f; x.gateDepth = 0.95f; x.gateCutSt = 8;   // v2 doc 0.35: the throb did not read
            x.lfoShape = L_SMOOTH; x.lfoRate = 0.5f; x.lfoCutSt = 5;
            x.aA = 1.5f; x.aD = 1; x.aS = 1; x.aR = 4;
            x.heatX = 150; x.heatTone = 4000;
            x.echoBeats = 0.75f; x.echoLp = 3000;
            x.revSize = 1.4f; x.revRt = 10; x.revPre = 0; x.revDamp = 3000; x.revWet = 0.35f; x.revLow = 200;
            x.kDrv = 0.67f; x.kEch = 0.30f;
            x.mwHeatDb = 8; x.mwCutSt = 12;
            x.trimDb = -4.2f; x.toneComp = -1.95f; }
        { Patch& x = p[i++];   // Bowed Metal: bowed-cymbal / waterphone wail
            x.name = "Bowed Metal"; x.cat = "DRONE"; x.hint = "SPARSE C2-C5"; x.mwText = "WAIL";
            x.a.type = Osc::Fm; x.a.fmRatio = 2.76f; x.a.fmI0 = 1.4f; x.a.fmI1 = 1.4f; x.a.fmTau = 1;
            x.b.type = Osc::Sine; x.b.semi = 5; x.b.cents = 33; x.b.db = -8;
            x.filt = Filt::SvfLp; x.cut = 6000; x.hp1 = 250;
            x.lfoShape = L_SMOOTH; x.lfoRate = 0.35f; x.lfoPitchC = 15; x.lfoFm = 0.6f; x.lfoAmpDb = 2; x.driftC = 4;
            x.aA = 2.0f; x.aD = 1; x.aS = 1; x.aR = 6; x.velDb = 4;
            x.ens = 0.3f;
            x.revSize = 1.6f; x.revRt = 16; x.revPre = 0.03f; x.revDamp = 6000; x.revWet = 0.50f; x.revLow = 250;
            x.shimSt = 7;
            x.cloud = 0.3f; x.cloudPitch[0] = 0.5f; x.cloudPitch[1] = 1; x.cloudN = 2;
            x.kShm = 0.57f;
            x.mwLfoRate = 4; x.mwFmI = 1.5f;
            x.trimDb = -20.8f; x.toneComp = 1.2f; }
        // ================================================================== TEXTURE
        { Patch& x = p[i++];   // Glass Veil
            x.name = "Glass Veil"; x.cat = "TEXTURE"; x.hint = "SPARSE NOTES C3+"; x.mwText = "MORE SHIMMER";
            x.a.type = Osc::Fm; x.a.fmRatio = 3.5f; x.a.fmI0 = 1.8f; x.a.fmI1 = 0.3f; x.a.fmTau = 2.5f;
            x.b.type = Osc::Sine; x.b.semi = 12; x.b.cents = 7; x.b.db = -12;
            x.filt = Filt::SvfLp; x.cut = 9000; x.hp1 = 300;
            x.aA = 0.01f; x.aD = 2.5f; x.aS = 0.35f; x.aR = 4.0f; x.velDb = 12;
            x.lfoShape = L_TRI; x.lfoRate = 0.25f; x.lfoFm = 0.4f;
            x.ens = 0.3f; x.echoBeats = 0.75f; x.echoLp = 5000;
            x.revSize = 1.5f; x.revRt = 14; x.revPre = 0.02f; x.revDamp = 7000; x.revWet = 0.50f; x.revLow = 250;
            x.cloud = 0.4f; x.cloudPitch[0] = 1; x.cloudPitch[1] = 2; x.cloudN = 2;
            x.kShm = 0.64f; x.kEch = 0.50f;
            x.mwShim = 0.15f; x.mwCloud = 0.3f;
            x.trimDb = -15.7f; x.toneComp = 1.5f; }
        { Patch& x = p[i++];   // Dust Cloud
            x.name = "Dust Cloud"; x.cat = "TEXTURE"; x.hint = "HOLD CHORDS"; x.mwText = "FASTER DUST";
            x.a.type = Osc::Wt; x.a.wt = WT_HOLLOW;
            x.noise = 2; x.noiseDb = -10; x.noiseBp = 2000; x.noiseQ = 2;
            x.filt = Filt::SvfBp; x.cut = 1200; x.q = 1.5f; x.kt = 0.3f;
            x.aA = 1.5f; x.aD = 1.0f; x.aS = 0.8f; x.aR = 5.0f; x.velDb = 4;
            x.lfoShape = L_SMOOTH; x.lfoRate = 3.0f; x.lfoCutSt = 12;
            x.revSize = 1.5f; x.revRt = 16; x.revPre = 0.0f; x.revDamp = 4000; x.revWet = 0.50f; x.revLow = 200;
            x.cloud = 0.8f; x.cloudPitch[0] = 0.5f; x.cloudPitch[1] = 1; x.cloudPitch[2] = 2; x.cloudN = 3;
            x.kShm = 0.50f;
            x.mwLfoRate = 4.0f;
            x.trimDb = -16.0f; x.toneComp = -1.8f; }
        { Patch& x = p[i++];   // Old Tape: tape-warbled worn memory pad
            x.name = "Old Tape"; x.cat = "TEXTURE"; x.hint = "CHORDS C2-C4"; x.mwText = "DEEPER WARBLE";
            x.a.type = Osc::Saw2; x.a.detune = 5; x.a.spread = 0.4f;
            x.b.type = Osc::Sine; x.b.semi = 12; x.b.db = -10;
            x.noise = 2; x.noiseDb = -30; x.noiseLp = 6000;
            x.filt = Filt::SvfLp; x.cut = 1800; x.reso = 0.1f; x.kt = 0.4f; x.hp1 = 150;
            x.lfoShape = L_SMOOTH; x.lfoRate = 0.7f; x.lfoPitchC = 14; x.lfoAmpDb = 1.5f;
            // no always-on flutter: the engine runs the vibrato at vibRate whenever vibC > 0, which would
            // turn the wheel's slow 1.2 Hz warble into a fast 6.5 Hz one; the wow is LFO1
            x.vibC = 0; x.driftC = 5;
            x.aA = 0.4f; x.aD = 1.0f; x.aS = 0.9f; x.aR = 2.5f;
            x.ens = 0.6f; x.echoBeats = 1.0f; x.echoLp = 2500;
            x.revSize = 1.2f; x.revRt = 6; x.revPre = 0.02f; x.revDamp = 3000; x.revWet = 0.35f; x.revLow = 200;
            x.kEch = 0.32f;
            x.mwVibC = 30; x.mwVibRate = 1.2f;
            x.trimDb = -12.0f; }
        { Patch& x = p[i++];   // Wind: wind and ocean bed, pitched by the key
            x.name = "Wind"; x.cat = "TEXTURE"; x.hint = "LOW=SEA HI=WIND"; x.mwText = "GALE";
            x.a.type = Osc::None;
            x.noise = 2; x.noiseDb = 0;
            x.filt = Filt::SvfBp; x.cut = 600; x.q = 5; x.kt = 1.0f;
            x.lfoShape = L_SMOOTH; x.lfoRate = 0.2f; x.lfoCutSt = 14; x.lfoAmpDb = 6; x.lfoPan = 0.6f;   // v2 doc: 0.12 Hz / 4 dB (gusts too faint)
            x.aA = 2.5f; x.aD = 1; x.aS = 1; x.aR = 5; x.velDb = 2;
            x.revSize = 1.5f; x.revRt = 12; x.revPre = 0; x.revDamp = 5000; x.revWet = 0.45f; x.revLow = 150;
            x.mwLfoRate = 5; x.mwCutSt = 6;
            x.trimDb = -11.6f; x.toneComp = 0.9f; }
        // ================================================================== PULSE
        { Patch& x = p[i++];   // Hybrid Pulse
            x.name = "Hybrid Pulse"; x.cat = "PULSE"; x.hint = "HOLD CHORD 1/16"; x.mwText = "BUILD-UP OPEN";
            x.a.type = Osc::Saw2; x.a.detune = 5;
            x.b.type = Osc::Pulse; x.b.pw = 0.5f; x.b.semi = -12; x.b.db = -6;
            x.filt = Filt::Lad24; x.cut = 900; x.reso = 0.3f; x.kt = 0.6f;
            x.gate = true; x.gateBeats = 0.25f;
            { const float a[16] = {1, .35f, .7f, .35f, 1, .35f, .7f, .35f, 1, .35f, .7f, .35f, 1, .5f, .8f, .6f};
              for (int k = 0; k < 16; ++k) x.acc[k] = a[k]; }
            x.gateTau = 0.065f; x.gateDepth = 1; x.gateCutSt = 24; x.gateCutTau = 0.05f;
            x.aA = 0.003f; x.aD = 0.2f; x.aS = 1; x.aR = 0.25f; x.velDb = 6;
            x.lfoShape = L_TRI; x.lfoRate = 0.11f; x.lfoCutSt = 4;
            x.echoBeats = 0.75f; x.echoLp = 4000;
            x.revSize = 1.0f; x.revRt = 3.5f; x.revPre = 0.01f; x.revDamp = 5000; x.revWet = 0.20f; x.revLow = 200;
            x.kDrv = 0.47f; x.kEch = 0.40f;
            x.mwCutSt = 24;
            x.trimDb = -2.4f; }
        { Patch& x = p[i++];   // Gallop
            x.name = "Gallop"; x.cat = "PULSE"; x.hint = "HOLD ROOT E0-E1"; x.mwText = "TIGHT > OPEN";
            x.mono = true; x.glide = 0.03f;
            x.a.type = Osc::Saw;
            x.b.type = Osc::Saw; x.b.semi = -12; x.b.db = -6;
            x.subOct = -1;
            x.filt = Filt::Lad24; x.cut = 320; x.reso = 0.35f; x.kt = 0.4f;
            x.gate = true; x.gateBeats = 0.25f;
            for (int k = 0; k < 16; ++k) x.acc[k] = (k % 4 == 1) ? 0.0f : 1.0f;
            x.gateTau = 0.045f; x.gateDepth = 1; x.gateCutSt = 24; x.gateCutTau = 0.035f;
            x.aA = 0.002f; x.aD = 0.1f; x.aS = 1; x.aR = 0.12f; x.velDb = 6;
            x.lfoShape = L_SINE; x.lfoRate = 0.2f; x.lfoCutSt = 3;
            x.heatX = 100; x.heatTone = 5000;
            x.revSize = 0.8f; x.revRt = 2.5f; x.revPre = 0; x.revDamp = 4000; x.revWet = 0.12f; x.revLow = 250;
            x.kDrv = 0.67f; x.kSub = 0.65f; x.panSpread = 0;
            x.mwGateTau = 0.16f;
            x.trimDb = 0.2f; }
        { Patch& x = p[i++];   // Heartbeat: sub lub-dub on every beat
            x.name = "Heartbeat"; x.cat = "PULSE"; x.hint = "HOLD E0 60-90BPM"; x.mwText = "HEAVIER BEAT";
            x.a.type = Osc::Sine;
            // vs the v2 doc: B -10 -> -6 dB, noise -26 -> -20 dB, cut 70 -> 90 Hz and 4 dB voice drive, so the
            // beat keeps its chest thump on small speakers instead of being a near-pure 41 Hz sine (crest 15 dB)
            x.b.type = Osc::Sine; x.b.semi = 12; x.b.db = -6;
            x.noise = 2; x.noiseDb = -20; x.voiceDriveDb = 4;
            x.filt = Filt::Lad24; x.cut = 90; x.reso = 0.1f; x.kt = 0; x.gateCutSt = 30; x.gateCutTau = 0.03f;
            x.gate = true; x.gateBeats = 0.25f;
            setAcc(x, {1, 0.55f, 0, 0});
            x.gateTau = 0.07f; x.gateDepth = 1; x.gateAtk = 0.004f;   // 4 ms beat onset: a thump, not a tick
            x.aA = 0.005f; x.aD = 0.3f; x.aS = 1; x.aR = 0.3f;
            x.heatX = 60; x.heatTone = 1500;
            x.revSize = 1.0f; x.revRt = 2.5f; x.revPre = 0; x.revDamp = 1500; x.revWet = 0.12f; x.revLow = 100;
            x.kDrv = 0.33f; x.panSpread = 0;
            x.mwGateTau = 0.09f;
            x.trimDb = 2.0f; x.toneComp = 1.55f; }
        { Patch& x = p[i++];   // Grid Arp
            x.name = "Grid Arp"; x.cat = "PULSE"; x.hint = "HOLD A CHORD"; x.mwText = "OPEN + RESO";
            x.arp = true; x.arpOct = 2;
            x.a.type = Osc::Saw2; x.a.detune = 4;
            x.b.type = Osc::Pulse; x.b.pw = 0.3f; x.b.semi = 12; x.b.db = -10;
            x.filt = Filt::Lad24; x.cut = 1200; x.reso = 0.4f; x.kt = 0.5f;
            x.gate = true; x.gateBeats = 0.25f;
            for (int k = 0; k < 16; ++k) x.acc[k] = (k % 4 == 0) ? 1.0f : (k % 4 == 2 ? 0.8f : 0.6f);
            x.gateTau = 0.09f; x.gateDepth = 0.45f; x.gateCutSt = 18; x.gateCutTau = 0.06f;
            x.aA = 0.002f; x.aD = 0.15f; x.aS = 0.6f; x.aR = 0.12f; x.velDb = 6;
            x.lfoShape = L_TRI; x.lfoRate = 0.125f; x.lfoCutSt = 6;
            x.echoBeats = 0.75f; x.echoLp = 4000;
            x.revSize = 1.2f; x.revRt = 5; x.revPre = 0.02f; x.revDamp = 5000; x.revWet = 0.25f; x.revLow = 200;
            x.kEch = 0.50f;
            x.mwCutSt = 18; x.mwReso = 0.2f;
            x.trimDb = -4.4f; }
        { Patch& x = p[i++];   // Night Arp: 80s synth-horror up-down 1/8 arp (E1 UpDown)
            x.name = "Night Arp"; x.cat = "PULSE"; x.hint = "HOLD C E G B C"; x.mwText = "OPEN FILTER";
            x.arp = true; x.arpOct = 1; x.arpMode = 2;
            x.a.type = Osc::Saw2; x.a.detune = 3;
            x.b.type = Osc::Pulse; x.b.pw = 0.5f; x.b.cents = 7; x.b.db = -3;
            x.filt = Filt::Lad24; x.cut = 700; x.reso = 0.45f; x.kt = 0.6f; x.gateCutSt = 20; x.gateCutTau = 0.12f;
            x.gate = true; x.gateBeats = 0.5f;
            setAcc(x, {1, 0.7f, 0.85f, 0.7f});
            x.gateTau = 0.15f; x.gateDepth = 0.35f;   // the amp envelope shapes each note; the gate adds the accents
            x.aA = 0.002f; x.aD = 0.25f; x.aS = 0.5f; x.aR = 0.2f;
            x.lfoShape = L_TRI; x.lfoRate = 0.05f; x.lfoCutSt = 10;
            x.ens = 0.5f; x.echoBeats = 0.75f; x.echoLp = 4000;
            x.revSize = 1.3f; x.revRt = 5; x.revPre = 0.02f; x.revDamp = 4500; x.revWet = 0.28f; x.revLow = 200;
            x.kEch = 0.40f;
            x.mwCutSt = 18;
            x.trimDb = -3.8f; x.toneComp = 1.3f; }
        // ================================================================== KEYS
        { Patch& x = p[i++];   // Felt Ghost
            x.name = "Felt Ghost"; x.cat = "KEYS"; x.hint = "SOFT KEYS"; x.mwText = "SOFT PEDAL";
            x.a.type = Osc::Fm; x.a.fmRatio = 1; x.a.fmI0 = 1.2f; x.a.fmI1 = 0.2f; x.a.fmTau = 1.2f;
            x.b.type = Osc::Sine; x.b.semi = 12; x.b.db = -18;
            x.noise = 1; x.noiseDb = -30; x.noiseBp = 3000; x.noiseQ = 1.5f; x.noiseAD = true; x.noiseA = 0; x.noiseD = 0.008f;
            x.filt = Filt::SvfLp; x.cut = 2500; x.kt = 0.6f; x.velSt = 18;
            x.aA = 0.002f; x.aD = 4.0f; x.aS = 0; x.aR = 1.2f; x.velDb = 18;
            x.lfoShape = L_SINE; x.lfoRate = 0.15f; x.lfoFm = 0.3f; x.lfoPitchC = 4;
            x.ens = 0.2f; x.echoBeats = 1.0f; x.echoLp = 4000;
            x.revSize = 1.4f; x.revRt = 8; x.revPre = 0.025f; x.revDamp = 4000; x.revWet = 0.40f; x.revLow = 150;
            x.kShm = 0.21f; x.kEch = 0.20f;
            x.mwCutSt = -24; x.mwRelMul = 2; x.mwOscADb = -4; x.mwFmI = -0.6f;
            x.trimDb = -11.4f; }
        { Patch& x = p[i++];   // Clockwork
            x.name = "Clockwork"; x.cat = "KEYS"; x.hint = "8THS C3-C5"; x.mwText = "MORE ECHO + FM";
            x.a.type = Osc::Fm; x.a.fmRatio = 2; x.a.fmI0 = 3; x.a.fmI1 = 0; x.a.fmTau = 0.25f;
            x.b.type = Osc::Sine; x.b.semi = 24; x.b.db = -18;
            x.filt = Filt::Off; x.hp1 = 200;
            x.aA = 0.001f; x.aD = 0.6f; x.aS = 0; x.aR = 0.8f; x.velDb = 12;
            x.lfoShape = L_SINE; x.lfoRate = 0.3f; x.lfoFm = 0.8f; x.lfoPan = 0.5f;
            x.echoBeats = 0.75f; x.echoLp = 5000;
            x.revSize = 1.2f; x.revRt = 6; x.revPre = 0.015f; x.revDamp = 6000; x.revWet = 0.35f; x.revLow = 200;
            x.kShm = 0.29f; x.kEch = 0.70f;
            x.mwEchoFb = 0.2f; x.mwFmI = 2;
            x.trimDb = -7.8f; x.toneComp = 1.6f; }
        { Patch& x = p[i++];   // Music Box: creepy, slightly detuned music box
            x.name = "Music Box"; x.cat = "KEYS"; x.hint = "MELODY C3-C5"; x.mwText = "WOBBLE";
            x.a.type = Osc::Fm; x.a.fmRatio = 3; x.a.fmI0 = 2.0f; x.a.fmI1 = 0.2f; x.a.fmTau = 0.12f;
            x.b.type = Osc::Sine; x.b.semi = 24; x.b.db = -14;
            x.filt = Filt::SvfLp; x.cut = 10000; x.hp1 = 500;
            x.aA = 0.001f; x.aD = 2.2f; x.aS = 0; x.aR = 2.0f; x.velDb = 10;
            x.lfoShape = L_SMOOTH; x.lfoRate = 0.7f; x.lfoPitchC = 6; x.driftC = 3;
            x.ens = 0.3f; x.echoBeats = 1.0f; x.echoLp = 5000;
            x.revSize = 1.3f; x.revRt = 7; x.revPre = 0.02f; x.revDamp = 7000; x.revWet = 0.40f; x.revLow = 300;
            x.kShm = 0.30f; x.kEch = 0.25f;
            x.mwVibC = 25; x.mwVibRate = 3.5f;
            x.trimDb = -8.5f; x.toneComp = 1.3f; }
        { Patch& x = p[i++];   // Harp Pluck: harp-like pluck for arpeggios and ostinatos
            x.name = "Harp Pluck"; x.cat = "KEYS"; x.hint = "ARPEGGIOS C2-C6"; x.mwText = "LET RING";
            x.a.type = Osc::Wt; x.a.wt = WT_HOLLOW;
            x.b.type = Osc::Saw; x.b.semi = 12; x.b.db = -9;   // v2 doc: -14 dB (too little string for the filter pluck to act on)
            x.filt = Filt::Lad12; x.cut = 900; x.reso = 0.1f; x.kt = 1.0f; x.envSt = 36; x.velSt = 18;
            x.fA = 0.001f; x.fD = 0.35f; x.fS = 0.05f; x.fR = 0.6f;
            x.aA = 0.001f; x.aD = 3.0f; x.aS = 0; x.aR = 1.8f; x.velDb = 12;
            x.ens = 0.3f; x.echoBeats = 0.75f; x.echoLp = 5000;
            x.revSize = 1.3f; x.revRt = 6; x.revPre = 0.02f; x.revDamp = 6000; x.revWet = 0.35f; x.revLow = 200;
            x.kEch = 0.24f;
            x.mwDecMul = 2; x.mwRelMul = 2;
            x.trimDb = -10.0f; }
        // ================================================================== BASS/LEAD
        { Patch& x = p[i++];   // Sub Pressure
            x.name = "Sub Pressure"; x.cat = "BASS/LEAD"; x.hint = "BASS E0-E2 MONO"; x.mwText = "MORE GRIT";
            x.mono = true; x.glide = 0.05f;
            x.a.type = Osc::Saw; x.a.db = -5;
            x.subOct = 0;
            x.filt = Filt::Lad24; x.cut = 550; x.kt = 0.3f;
            x.aA = 0.005f; x.aD = 0.3f; x.aS = 1; x.aR = 0.25f; x.velDb = 6;
            x.lfoShape = L_SINE; x.lfoRate = 0.3f; x.lfoCutSt = 6;
            x.heatX = 220; x.heatTone = 5000;
            x.revSize = 1.0f; x.revRt = 2; x.revPre = 0; x.revDamp = 3000; x.revWet = 0.05f; x.revLow = 300;
            x.kDrv = 0.60f; x.kSub = 1.0f; x.panSpread = 0;
            x.mwOscADb = 8; x.mwCutSt = 12;
            x.trimDb = -11.9f; }
        { Patch& x = p[i++];   // Octave Bass: clean sub plus a gritty upper octave, mono legato
            x.name = "Octave Bass"; x.cat = "BASS/LEAD"; x.hint = "LONG NOTES E1-E2"; x.mwText = "OPEN + GRIT";
            x.mono = true; x.glide = 0.08f;
            x.a.type = Osc::Saw2; x.a.detune = 6;
            x.b.type = Osc::Pulse; x.b.pw = 0.5f; x.b.semi = 12; x.b.db = -10;
            x.subOct = -1; x.voiceDriveDb = 3;
            x.filt = Filt::Lad24; x.cut = 320; x.reso = 0.25f; x.kt = 0.5f; x.envSt = 14;
            x.fA = 0.25f; x.fD = 2.0f; x.fS = 0.5f; x.fR = 1.5f;
            x.aA = 0.12f; x.aD = 1.0f; x.aS = 1.0f; x.aR = 1.2f; x.velDb = 6;
            x.lfoShape = L_SINE; x.lfoRate = 0.1f; x.lfoCutSt = 3;
            x.heatX = 140; x.heatTone = 3500;
            x.revSize = 1.2f; x.revRt = 4; x.revPre = 0; x.revDamp = 2500; x.revWet = 0.15f; x.revLow = 250;
            x.kDrv = 0.62f; x.kSub = 0.90f; x.panSpread = 0;
            x.mwCutSt = 18; x.mwHeatDb = 6;
            x.trimDb = -9.3f; }
        { Patch& x = p[i++];   // Neon Bass: CS-80-style brass bass, poly
            x.name = "Neon Bass"; x.cat = "BASS/LEAD"; x.hint = "SWELLS C1-C2"; x.mwText = "OPEN + VIBRATO";
            x.a.type = Osc::Saw2; x.a.detune = 7;
            x.b.type = Osc::Pulse; x.b.pw = 0.4f; x.b.db = -3;
            x.pwmRate = 0.35f; x.pwmDepth = 0.15f;
            x.subOct = -1;
            x.filt = Filt::Lad24; x.cut = 260; x.reso = 0.2f; x.kt = 0.4f; x.envSt = 34; x.velSt = 20; x.velEnv = 0.7f; x.hp1 = 35;
            x.fA = 0.08f; x.fD = 1.2f; x.fS = 0.35f; x.fR = 0.8f;
            x.aA = 0.03f; x.aD = 1.5f; x.aS = 0.8f; x.aR = 0.9f; x.velDb = 10;
            x.scoopSt = -0.4f; x.scoopT = 0.07f;
            x.ens = 0.5f; x.echoBeats = 1.5f; x.echoLp = 3000;
            x.revSize = 1.4f; x.revRt = 8; x.revPre = 0.03f; x.revDamp = 3500; x.revWet = 0.32f; x.revLow = 180;
            x.kSub = 0.55f; x.kEch = 0.30f;
            x.mwCutSt = 12; x.mwVibC = 15; x.mwVibRate = 5.5f;
            x.trimDb = -8.0f; x.toneComp = 1.95f; }
        { Patch& x = p[i++];   // Future Lead: Vangelis-style expressive brass lead
            x.name = "Future Lead"; x.cat = "BASS/LEAD"; x.hint = "MELODY C3-C5"; x.mwText = "PRESS=SWELL+VIB";
            x.mono = true; x.glide = 0.04f; x.bend = 12;
            x.a.type = Osc::Saw2; x.a.detune = 6; x.a.spread = 0.3f;
            x.b.type = Osc::Pulse; x.b.pw = 0.45f; x.b.cents = 4; x.b.db = -4;
            x.pwmRate = 0.25f; x.pwmDepth = 0.12f;
            x.filt = Filt::Lad12; x.cut = 600; x.reso = 0.15f; x.kt = 0.7f; x.envSt = 30; x.velSt = 24; x.velEnv = 0.8f; x.hp1 = 120;
            x.fA = 0.18f; x.fD = 1.5f; x.fS = 0.45f; x.fR = 1.2f;
            x.aA = 0.08f; x.aD = 1.5f; x.aS = 0.85f; x.aR = 1.4f; x.velDb = 10;
            x.scoopSt = -0.3f; x.scoopT = 0.08f;
            x.ens = 0.4f; x.echoBeats = 1.5f; x.echoLp = 3500;
            x.revSize = 1.5f; x.revRt = 9; x.revPre = 0.04f; x.revDamp = 5000; x.revWet = 0.38f; x.revLow = 150;
            x.kEch = 0.40f;
            x.mwCutSt = 10; x.mwVibC = 25; x.mwVibRate = 5.5f;
            x.trimDb = -10.1f; }

        // start phases of the struck patches (Patch::strike): out of 48 sets the one whose level and spectrum are closest
        // to the average of the random phases of version 1.0
        static const int seeds[][2] = {{13, 24}, {14, 10}, {15, 33}, {16, 668}, {18, 36790}, {20, 5},  {21, 10}, {22, 80},
                                       {23, 18}, {28, 14}, {35, 8},  {39, 14}, {40, 14}, {41, 18}, {42, 12}, {43, 59},
                                       {44, 42}, {45, 42}, {46, 38}, {47, 34}, {48, 3},  {49, 42}, {50, 59}, {51, 28}};
        for (const auto& s : seeds) p[s[0]].phaseSeed = s[1];
        addNew(p + kNumOldPatches);
        // further sets for the hits that follow (Patch::hitSeed). In both eras, on single keys and on chords, each is within
        // 0.5 dB of the first and close to it in every octave, and the sets of one patch are as unlike as that allows.
        // Heartbeat and Sub Pressure have none: with the same lows they are the same sound.
        static const struct { const char* name; uint16_t s[kHitVariants - 1]; } alts[] = {
            {"Spiccato", {7838, 31634, 25094, 39669}}, {"Shriek", {2641, 6155, 4303, 1496}}, {"Braam", {4724, 804, 476, 687}},
            {"Braam Stab", {5555, 6334, 7491, 2711}}, {"Leviathan", {37651, 48952, 21065, 49902}},
            {"Titan Brass", {2479, 3400, 2106, 1096}}, {"Impact Boom", {507, 503, 317, 959}}, {"Anvil", {154}},
            {"Sub Drop", {117, 126, 4}}, {"Downfall", {5374, 14565, 19400, 17909}}, {"Glass Veil", {11, 134, 15}},
            {"Hybrid Pulse", {1099, 372, 333, 3501}}, {"Gallop", {5071, 7838, 1576, 3506}},
            {"Grid Arp", {171, 2758, 1272, 4727}}, {"Night Arp", {425, 2498, 640, 1168}}, {"Felt Ghost", {864}},
            {"Clockwork", {981}}, {"Music Box", {388, 651, 714, 775}}, {"Harp Pluck", {3, 111, 63, 62}},
            {"Octave Bass", {156, 57, 27, 20}}, {"Neon Bass", {630, 3657, 4179, 1047}},
            {"Future Lead", {306, 452, 521, 77}}, {"Hybrid Braam", {1797, 1883, 3722, 1967}},
            {"Downtune Hit", {3718, 993, 2202, 2776}}, {"Doom Organ", {4478, 3943, 4543, 337}},
            {"Djent Pulse", {2242, 4787, 600, 1589}}, {"Triplet Run", {3649, 1147, 4570, 3253}},
            {"Riff Layer", {139, 2576, 2160, 3537}}, {"Red Alert", {30, 91, 88, 100}}};
        for (const auto& s : alts)
            for (int k = 0; k < kNumPatches; ++k)
                if (!std::strcmp(p[k].name, s.name)) std::copy(s.s, s.s + kHitVariants - 1, p[k].phaseAlt);
        for (int k = 0; k < kNumPatches; ++k) m[k] = p[k];
        makeModern(m);
        makeClassic(p);

        // ------------------------------------------------------------------ test patches
        for (int k = 0; k < TP_COUNT; ++k) {
            Patch& x = t[k];
            x.name = "Test"; x.cat = "TEST";
            x.a.type = Osc::Sine; x.filt = Filt::Off;
            x.aA = 0.005f; x.aD = 0.3f; x.aS = 1; x.aR = 0.05f; x.velDb = 0;
            x.driftC = 0; x.panSpread = 0; x.revWet = 0; x.trimDb = 0;
        }
        t[TP_SINE_GATE].gate = true;
        { const float a[16] = {1, .35f, .7f, .35f, 1, .35f, .7f, .35f, 1, .35f, .7f, .35f, 1, .5f, .8f, .6f};
          for (int k = 0; k < 16; ++k) t[TP_SINE_GATE].acc[k] = a[k]; }
        t[TP_SINE_GATE].gateTau = 0.05f;
        t[TP_SINE_ARP].arp = true; t[TP_SINE_ARP].gate = true; t[TP_SINE_ARP].gateDepth = 0.4f;
        t[TP_SINE_ARP].aR = 0.03f;
        t[TP_SINE_ECHO].echoBeats = 0.75f; t[TP_SINE_ECHO].echoLp = 16000;
        // E1 arp modes (1 octave)
        for (int k : {TP_ARP_DOWN, TP_ARP_UPDOWN, TP_ARP_RANDOM}) {
            t[k] = t[TP_SINE_ARP];
            t[k].arpOct = 1;
        }
        t[TP_ARP_DOWN].arpMode = 1; t[TP_ARP_UPDOWN].arpMode = 2; t[TP_ARP_RANDOM].arpMode = 3;
        // E3 formant shift: saw through the "A" formants, unshifted and x1.22
        for (int k : {TP_FMT, TP_FMT_HI}) {
            t[k].a.type = Osc::Saw; t[k].filt = Filt::Formant; t[k].vowel = 2.0f / 3.0f;
        }
        t[TP_FMT_HI].fmtShift = 1.22f;
        // E4 inverted LFO pitch on OSC B: A sine at the note, B sine an octave up, square LFO +-20 cents
        t[TP_LFO_INV].b.type = Osc::Sine; t[TP_LFO_INV].b.semi = 12;
        t[TP_LFO_INV].lfoShape = L_SQR; t[TP_LFO_INV].lfoRate = 0.05f; t[TP_LFO_INV].lfoPitchC = 20; t[TP_LFO_INV].lfoPitchBInv = true;
    }
};

// ------------------------------------------------------------------ ERA = MODERN: what changes in the first 52
void makeModern(Patch* p) {
    auto at = [p](const char* n) -> Patch& {
        for (int k = 0; k < kNumOldPatches; ++k) if (!std::strcmp(p[k].name, n)) return p[k];
        return p[0];
    };
    // noise layers that stand alone or carry the top end are stereo
    static const struct { const char* name; float wide; } wide[] = {
        {"Horizon", 1}, {"Flautando", 1}, {"Braam Rise", 0.6f}, {"Leviathan", 0.6f}, {"Whoosh", 0.7f}, {"Rise Up", 1},
        {"Downfall", 1}, {"Fury Swell", 0.8f}, {"Dust Cloud", 1}, {"Wind", 0.8f}, {"Old Tape", 1}};
    for (const auto& w : wide) at(w.name).noiseWide = w.wide;
    // the choirs sang through one mono formant bank; now each side has its own
    at("Requiem").a.spread = 0.6f;
    at("Ash Choir").a.spread = 0.6f;
    at("Seraph").a.spread = 0.5f;
    // filters far above the partials: TONE tilts the spectrum instead
    at("Cathedral").toneTilt = true;
    at("Endless Fall").toneTilt = true;
    { Patch& x = at("Rise Up");      // the riser stopped at 5 kHz and its noise was masked: no lift at the end
      x.riserCutSt = 76; x.noiseDb = 6; x.heatTone = 12000; x.revDamp = 8000; }
    { Patch& x = at("Braam Rise"); x.riserCutSt = 66; x.heatTone = 9000; }
    { Patch& x = at("Fury Swell"); x.noiseDb = -2; x.cut = 420; x.heatTone = 9000; }
    { Patch& x = at("Iron Cluster"); x.cut = 480; x.heatTone = 6000; }
    { Patch& x = at("Sub Pressure"); x.a.db = 1; x.cut = 900; x.toneComp = -1.0f; }       // was a bare sine below 80 Hz
    { Patch& x = at("Octave Bass"); x.cut = 560; x.b.db = -5; x.heatTone = 5000; }
    { Patch& x = at("Neon Bass"); x.cut = 480; x.toneComp = 0.7f; }
    { Patch& x = at("Heartbeat"); x.b.db = -2; x.voiceDriveDb = 3; x.noiseDb = -24; x.gateAtk = 0.007f; x.aA = 0.012f; x.cut = 120; x.heatTone = 2200; }
    at("Reactor").voiceDriveDb = 3.5f;                                // DRIVE moved the level by 2.1 dB
    { Patch& x = at("Abyss"); x.cut = 380; x.heatTone = 4500; }
    at("Music Box").ens = 0.2f;                                      // 3.7 dB lost in mono
    { Patch& x = at("Sub Drop"); x.aD = 4; x.riserPitch = -21.5f; x.toneBody = 12; }
    at("Impact Boom").toneBody = 8;      // had faded 24 dB before it had fallen an octave
    // its last note still rings when the next one starts, so the oscillators just ran on and equal notes were up to 5 dB apart.
    // Two sets that are equally loud on every key: with more of them the echo adds up differently from note to note
    { Patch& x = at("Future Lead"); x.runOn = x.rephase = true; x.phaseSeed = 3294;
      std::fill(x.phaseAlt, x.phaseAlt + kHitVariants - 1, (uint16_t)0); x.phaseAlt[0] = 52222; }
    // level match on the phrase of the play hint (1.0: -28 to -11 LUFS)
    static const struct { const char* name; float db; } trim[] = {
        {"Horizon", 0.5f}, {"Velvet", 1.1f}, {"Neon Rain", 1.1f}, {"Cathedral", 1.3f}, {"Black Sun", -0.5f},
        {"Requiem", -2.6f}, {"Seraph", 1.0f}, {"Dark Monks", 3.1f}, {"Ice Strings", -0.8f}, {"Crescendo", 0.8f},
        {"Tremolo", 1.4f}, {"Flautando", 1.9f}, {"Spiccato", 0.6f}, {"Shriek", -3.1f}, {"Braam", 1.3f},
        {"Braam Rise", 0.5f}, {"Leviathan", -0.2f}, {"Iron Cluster", -0.7f}, {"Titan Brass", 0.6f}, {"Impact Boom", 0.5f},
        {"Anvil", 4.2f}, {"Sub Drop", -2.0f}, {"Whoosh", 2.1f}, {"Rise Up", -2.4f}, {"Endless Rise", 1.4f},
        {"Endless Fall", 1.9f}, {"Downfall", 3.5f}, {"Fury Swell", 2.8f}, {"Abyss", 3.9f}, {"Throat", 2.4f},
        {"Dread", 3.2f}, {"Reactor", 4.3f}, {"Bowed Metal", -0.5f}, {"Dust Cloud", 0.4f}, {"Wind", 2.9f},
        {"Hybrid Pulse", -3.6f}, {"Gallop", 0.6f}, {"Heartbeat", -1.3f}, {"Grid Arp", 0.9f}, {"Night Arp", 0.8f}, {"Felt Ghost", 1.1f},
        {"Clockwork", -2.2f}, {"Music Box", -4.4f}, {"Harp Pluck", -1.2f}, {"Sub Pressure", 1.9f}, {"Octave Bass", -1.6f},
        {"Neon Bass", 2.4f}, {"Future Lead", -1.8f}};
    for (const auto& t : trim) at(t.name).levelDb = t.db;
    // many loud notes, noise above all: the limiter holds the samples, but the wave between them went over 0 dBFS
    at("Rise Up").ceilDb = -1.7f; at("Whoosh").ceilDb = -0.9f; at("Impact Boom").ceilDb = -0.6f;
    at("Downfall").ceilDb = -0.6f; at("Anvil").ceilDb = -0.7f;
}

// ------------------------------------------------------------------ ERA = CLASSIC: as loud and as even as 1.0 was on average
void makeClassic(Patch* p) {
    auto at = [p](const char* n) -> Patch& {
        for (int k = 0; k < kNumOldPatches; ++k) if (!std::strcmp(p[k].name, n)) return p[k];
        return p[0];
    };
    // 1.0 let the oscillators run on when a key was played again before its sound had died. A new start made these sounds
    // uneven (random phases against the tail), or they never got through their slow attack (Leviathan: 8 dB softer on sixteenths)
    for (const char* n : {"Endless Rise", "Endless Fall", "Braam Rise", "Leviathan", "Glass Veil", "Clockwork", "Harp Pluck"}) at(n).runOn = true;
    { Patch& x = at("Octave Bass"); x.runOn = x.rephase = true; }
    // start phases whose level is that of the average note of 1.0 (64 to 96 random ones) on every key, short, long and in chords.
    // Leviathan and Clockwork: also chosen for even repeats while they run on. On Clockwork the LFO decides that
    static const struct { const char* name; int first; uint16_t s[kHitVariants - 1]; } sets[] = {
        {"Braam", 61425, {21571, 46311, 21999, 47519}}, {"Impact Boom", 35875, {47241, 3941, 41347, 12091}},
        {"Felt Ghost", 54045, {29484, 52047, 19428, 3304}}, {"Future Lead", 48927, {54690, 42884, 34908, 36379}},
        {"Leviathan", 24655, {40097, 55172, 20078, 50033}}, {"Clockwork", 52012, {58796}}};
    for (const auto& s : sets) {
        Patch& x = at(s.name);
        x.phaseSeed = s.first;
        std::copy(s.s, s.s + kHitVariants - 1, x.phaseAlt);
    }
    // Night Arp: no sets of its own, equal steps are most even with the common ones
    static const struct { const char* name; float db; } trim[] = {
        {"Night Arp", -0.25f}, {"Clockwork", 0.2f}, {"Titan Brass", -0.3f}, {"Braam Stab", 0.25f}};
    for (const auto& t : trim) at(t.name).levelDb = t.db;
}

// ------------------------------------------------------------------ patches added in 1.1
void addNew(Patch* p) {
    { Patch& x = *p++;   // Aurora: open glass pad with a halo a fifth above
        x.name = "Aurora"; x.cat = "PAD"; x.hint = "CHORDS C3-C5"; x.mwText = "GLASS + VIBRATO";
        x.a.type = Osc::Wt; x.a.wt = WT_GLASS; x.a.morph = 0.25f;
        x.b.type = Osc::SS7; x.b.detune = 0.30f; x.b.mix = 0.5f; x.b.db = -7; x.b.hpF0 = true;
        x.filt = Filt::SvfLp; x.cut = 4200; x.reso = 0.05f; x.kt = 0.5f; x.hp1 = 180; x.velSt = 12;
        x.noise = 1; x.noiseDb = -30; x.noiseBp = 7000; x.noiseQ = 0.8f; x.noiseWide = 1;
        x.aA = 0.7f; x.aD = 1.5f; x.aS = 0.85f; x.aR = 4.0f; x.velDb = 5;
        x.lfoShape = L_TRI; x.lfoRate = 0.13f; x.lfoMorph = 0.3f; x.lfoCutSt = 4; x.lfoPitchC = 2;
        x.ens = 0.7f; x.echoBeats = 0.75f; x.echoLp = 7000;
        x.revSize = 1.5f; x.revRt = 11; x.revPre = 0.03f; x.revDamp = 8000; x.revWet = 0.42f; x.revLow = 220;
        x.shimSt = 7; x.cloud = 0.3f; x.cloudPitch[0] = 1; x.cloudPitch[1] = 2; x.cloudN = 2;
        x.kShm = 0.43f; x.kEch = 0.30f; x.kAir = 0.25f;
        x.mwMorph = 0.9f; x.mwCutSt = 14; x.mwVibC = 14;
        x.trimDb = -16.0f; x.levelDb = -0.9f; }
    { Patch& x = *p++;   // Frozen Choir: a bright vowel held in ice
        x.name = "Frozen Choir"; x.cat = "CHOIR"; x.hint = "CHORDS C3-C5"; x.mwText = "MORE ICE";
        x.a.type = Osc::Saw2; x.a.detune = 7; x.a.spread = 0.8f;
        x.noise = 2; x.noiseDb = -17; x.noiseBp = 5000; x.noiseQ = 0.7f; x.noiseWide = 1;
        x.filt = Filt::Formant; x.vowel = 0.92f; x.fmtShift = 1.12f; x.hp1 = 300;
        x.lfoShape = L_SMOOTH; x.lfoRate = 0.15f; x.lfoVowel = 0.08f; x.lfoAmpDb = 2;
        x.aA = 2.0f; x.aD = 1.0f; x.aS = 1.0f; x.aR = 6.0f; x.velDb = 3;
        x.ens = 0.5f;
        x.revSize = 1.7f; x.revRt = 20; x.revPre = 0.02f; x.revDamp = 9000; x.revWet = 0.52f; x.revLow = 300;
        x.cloud = 0.8f; x.cloudPitch[0] = 1; x.cloudPitch[1] = 2; x.cloudPitch[2] = 1.5f; x.cloudN = 3;
        x.kShm = 0.57f;
        x.mwCloud = 0.2f; x.mwShim = 0.12f;
        x.trimDb = -18.0f; x.levelDb = 5.0f; }
    { Patch& x = *p++;   // Hybrid Braam: the braam with teeth, for dense mixes
        x.name = "Hybrid Braam"; x.cat = "BRASS"; x.hint = "C1+C2 HOLD 2S"; x.mwText = "HEAT + BITE";
        x.a.type = Osc::SS7; x.a.detune = 0.30f; x.a.mix = 0.6f; x.a.spread = 0.7f;
        x.b.type = Osc::Pulse; x.b.pw = 0.22f; x.b.semi = -12; x.b.db = -9;
        x.subOct = -1; x.voiceDriveDb = 14;
        x.noise = 1; x.noiseDb = -14;
        x.filt = Filt::Lad12; x.cut = 1300; x.reso = 0.25f; x.kt = 0.4f; x.envSt = 42; x.velEnv = 0.4f;
        x.fA = 0.025f; x.fD = 1.4f; x.fS = 0.6f; x.fR = 1.2f;
        x.aA = 0.008f; x.aD = 2.0f; x.aS = 0.85f; x.aR = 1.2f; x.velDb = 10;
        x.scoopSt = -1.0f; x.scoopT = 0.05f; x.sagSt = -2.0f; x.sagT = 3.5f;
        x.lfoShape = L_SQR; x.lfoRate = 11.0f; x.lfoCutSt = 3; x.lfoPitchC = 4;
        x.heatX = 140; x.heatTone = 12000;
        x.revSize = 1.3f; x.revRt = 4.5f; x.revPre = 0.03f; x.revDamp = 6500; x.revWet = 0.24f; x.revLow = 220;
        x.bend = 12;
        x.kDrv = 0.75f; x.kSub = 0.25f; x.kAir = 0.30f; x.panSpread = 0;
        x.mwHeatDb = 10; x.mwFenvSt = 12;
        x.trimDb = -12.0f; x.levelDb = 0.6f; x.ceilDb = -0.3f; }
    { Patch& x = *p++;   // Downtune Hit: pick, chug and sub in one key, to double a breakdown hit
        x.name = "Downtune Hit"; x.cat = "HIT"; x.hint = "DOWNBEAT E0-E1"; x.mwText = "LET IT RING";
        x.a.type = Osc::Saw2; x.a.detune = 11; x.a.spread = 0.8f; x.a.semi = 12;
        x.b.type = Osc::Saw; x.b.semi = 19; x.b.db = -9;
        x.subOct = -1; x.voiceDriveDb = 14;
        x.noise = 1; x.noiseDb = 9; x.noiseAD = true; x.noiseA = 0; x.noiseD = 0.018f; x.noiseBp = 2600; x.noiseQ = 0.7f; x.noiseWide = 0.5f;
        x.filt = Filt::Lad12; x.cut = 1800; x.reso = 0.15f; x.kt = 0.3f; x.envSt = 36; x.velEnv = 0.4f;
        x.fA = 0.001f; x.fD = 0.4f; x.fS = 0.4f; x.fR = 0.3f;
        x.aA = 0.001f; x.aD = 1.1f; x.aS = 0; x.aR = 0.9f; x.velDb = 10;
        x.scoopSt = 5; x.scoopT = 0.02f; x.sagSt = -1.0f; x.sagT = 1.0f;
        x.lfoShape = L_SMOOTH; x.lfoRate = 5; x.lfoPitchC = 10; x.lfoCutSt = 4;
        x.heatX = 110; x.heatTone = 7000;
        x.revSize = 1.0f; x.revRt = 2.5f; x.revPre = 0.01f; x.revDamp = 5000; x.revWet = 0.20f; x.revLow = 220;
        x.kDrv = 0.75f; x.kSub = 0.45f; x.panSpread = 0;
        x.mwDecMul = 3; x.mwRelMul = 2;
        x.trimDb = -2.0f; x.levelDb = -0.5f; x.ceilDb = -1.4f; }
    { Patch& x = *p++;   // White Riser: noise only, fits every key
        x.name = "White Riser"; x.cat = "RISER"; x.hint = "START 4 BARS OUT"; x.mwText = "MANUAL POSITION";
        x.a.type = Osc::None;
        x.noise = 1; x.noiseDb = 0; x.noiseWide = 1;
        x.filt = Filt::SvfBp; x.cut = 260; x.q = 1.6f;
        x.riser = Riser::Rise; x.riserBars = 4; x.riserCutSt = 62; x.riserAmp0 = 0.12f; x.riserAmp1 = 1; x.riserTrem = 0.35f;
        x.riserHeat0 = 0; x.riserHeat1 = 8; x.riserWet = 0.25f;
        x.aA = 0.05f; x.aD = 0.1f; x.aS = 1; x.aR = 2.0f; x.velDb = 3;
        x.lfoShape = L_SINE; x.lfoRate = 0.35f; x.lfoCutSt = 5; x.lfoPan = 0.4f;
        x.heatX = 300; x.heatTone = 14000;
        x.revSize = 1.3f; x.revRt = 5; x.revPre = 0; x.revDamp = 9000; x.revWet = 0.28f; x.revLow = 300;
        x.mwRiser = true; x.toneComp = 1.9f;
        x.trimDb = -6.0f; x.levelDb = -1.9f; x.ceilDb = -2.5f; }
    { Patch& x = *p++;   // Backward: a chord played in reverse, cut dead on the downbeat
        x.name = "Backward"; x.cat = "RISER"; x.hint = "CHORD 1 BAR OUT"; x.mwText = "HOLD AFTER PEAK";
        x.a.type = Osc::Fm; x.a.fmRatio = 2; x.a.fmI0 = 1.6f; x.a.fmI1 = 1.6f; x.a.fmTau = 1;
        x.b.type = Osc::Saw2; x.b.detune = 8; x.b.db = -8;
        x.filt = Filt::SvfLp; x.cut = 500; x.kt = 0.5f; x.hp1 = 120;
        x.riser = Riser::Swell; x.riserBars = 1; x.riserCutSt = 48;
        x.aA = 0.001f; x.aD = 0.03f; x.aS = 0; x.aR = 0.05f; x.velDb = 4;
        x.lfoShape = L_SMOOTH; x.lfoRate = 2.5f; x.lfoPitchC = 12; x.lfoFm = 0.4f;
        x.ens = 0.5f;
        x.revSize = 1.0f; x.revRt = 2.5f; x.revPre = 0; x.revDamp = 6000; x.revWet = 0.22f; x.revLow = 200;
        x.kShm = 0.15f;
        x.mwSustain = 1;
        x.trimDb = -8.0f; x.levelDb = -5.2f; }
    { Patch& x = *p++;   // Doom Organ: combo organ into a cranked stack
        x.name = "Doom Organ"; x.cat = "KEYS"; x.hint = "FIFTHS C1-C3"; x.mwText = "LESLIE FAST";
        x.a.type = Osc::Wt; x.a.wt = WT_ORGAN; x.a.morph = 0.5f;
        x.b.type = Osc::Wt; x.b.wt = WT_HOLLOW; x.b.semi = 12; x.b.db = -9;
        x.subOct = -1; x.voiceDriveDb = 6;
        x.noise = 1; x.noiseDb = -12; x.noiseAD = true; x.noiseA = 0; x.noiseD = 0.006f; x.noiseBp = 2500;   // key click
        x.filt = Filt::SvfLp; x.cut = 3800; x.reso = 0.1f; x.kt = 0.5f; x.velSt = 8;
        x.aA = 0.006f; x.aD = 0.4f; x.aS = 0.9f; x.aR = 0.25f; x.velDb = 4;
        x.lfoShape = L_SINE; x.lfoRate = 0.9f; x.lfoAmpDb = 1.5f; x.lfoPan = 0.35f; x.lfoPitchC = 4; x.lfoMorph = 0.15f;
        x.ens = 0.35f;
        x.heatX = 110; x.heatTone = 6500;
        x.revSize = 1.2f; x.revRt = 4; x.revPre = 0.02f; x.revDamp = 4000; x.revWet = 0.22f; x.revLow = 200;
        x.kDrv = 0.72f; x.kSub = 0.60f;
        x.mwLfoRate = 7; x.mwMorph = 0.3f;
        x.trimDb = -14.0f; x.levelDb = -2.2f; }
    { Patch& x = *p++;   // Data Rain: random plucks falling over three octaves
        x.name = "Data Rain"; x.cat = "TEXTURE"; x.hint = "HOLD CHORD C2-C4"; x.mwText = "DENSER + FM";
        x.arp = true; x.arpOct = 3; x.arpMode = 3;
        x.a.type = Osc::Fm; x.a.fmRatio = 5; x.a.fmI0 = 1.8f; x.a.fmI1 = 0.1f; x.a.fmTau = 0.07f;
        x.b.type = Osc::Pulse; x.b.pw = 0.12f; x.b.db = -14;
        x.filt = Filt::SvfLp; x.cut = 4200; x.reso = 0.35f; x.kt = 0.5f; x.hp1 = 250;
        x.gate = true; x.gateBeats = 0.25f;
        setAcc(x, {1, 0.25f, 0.6f, 0, 0.8f, 0.4f, 0, 0.9f, 0.3f, 0.7f, 0, 1, 0.25f, 0.5f, 0.85f, 0.35f});
        x.gateTau = 0.05f; x.gateDepth = 1; x.gateCutSt = 10; x.gateCutTau = 0.04f;
        x.aA = 0.001f; x.aD = 0.22f; x.aS = 0.15f; x.aR = 0.25f; x.velDb = 8;
        x.lfoShape = L_SH; x.lfoRate = 8; x.lfoCutSt = 12; x.lfoPan = 0.9f; x.lfoFm = 0.5f;
        x.echoBeats = 0.75f; x.echoLp = 6500;
        x.revSize = 1.4f; x.revRt = 8; x.revPre = 0.01f; x.revDamp = 7000; x.revWet = 0.38f; x.revLow = 280;
        x.cloud = 0.25f; x.cloudPitch[0] = 2; x.cloudPitch[1] = 1; x.cloudN = 2;
        x.kShm = 0.25f; x.kEch = 0.55f;
        x.mwFmI = 1.5f; x.mwCloud = 0.4f;
        x.trimDb = -6.0f; x.levelDb = -0.9f; }
    { Patch& x = *p++;   // Djent Pulse: 3-3-2 chug under the riff
        x.name = "Djent Pulse"; x.cat = "PULSE"; x.hint = "HOLD E0 - 3-3-2"; x.mwText = "TIGHT > OPEN";
        x.mono = true; x.glide = 0.02f;
        x.a.type = Osc::Saw2; x.a.detune = 9; x.a.spread = 0.7f; x.a.semi = 12;
        x.b.type = Osc::Pulse; x.b.pw = 0.35f; x.b.db = -15;
        x.subOct = -1; x.voiceDriveDb = 12;
        x.filt = Filt::Lad12; x.cut = 1500; x.reso = 0.3f; x.kt = 0.3f;
        x.gate = true; x.gateBeats = 0.25f;
        setAcc(x, {1, 0, 0, 1, 0, 0, 0.85f, 0});
        x.gateTau = 0.055f; x.gateDepth = 1; x.gateCutSt = 30; x.gateCutTau = 0.04f;
        x.aA = 0.002f; x.aD = 0.1f; x.aS = 1; x.aR = 0.1f; x.velDb = 6;
        x.lfoShape = L_TRI; x.lfoRate = 0.25f; x.lfoCutSt = 7;
        x.heatX = 120; x.heatTone = 7500;
        x.revSize = 0.8f; x.revRt = 1.6f; x.revPre = 0; x.revDamp = 5000; x.revWet = 0.10f; x.revLow = 280;
        x.kDrv = 0.75f; x.kSub = 0.45f; x.panSpread = 0;
        x.mwGateTau = 0.14f;
        x.trimDb = 1.0f; x.levelDb = -1.1f; }
    { Patch& x = *p++;   // Triplet Run: 12/8 string machine for shuffled double bass
        x.name = "Triplet Run"; x.cat = "PULSE"; x.hint = "HOLD CHORD 12/8"; x.mwText = "BUILD-UP OPEN";
        x.a.type = Osc::SS7; x.a.detune = 0.16f; x.a.mix = 0.4f; x.a.spread = 0.6f;
        x.b.type = Osc::Saw; x.b.semi = -12; x.b.db = -5;
        x.filt = Filt::Lad12; x.cut = 900; x.reso = 0.12f; x.kt = 0.6f; x.hp1 = 70;
        x.gate = true; x.gateBeats = 1.0f / 6.0f; x.accLen = 12;
        setAcc(x, {1, 0.35f, 0.45f, 0.75f, 0.35f, 0.45f, 0.9f, 0.35f, 0.45f, 0.75f, 0.5f, 0.6f});
        x.gateTau = 0.05f; x.gateDepth = 0.95f; x.gateCutSt = 26; x.gateCutTau = 0.045f; x.gateAtk = 0.004f;
        x.aA = 0.005f; x.aD = 0.2f; x.aS = 1; x.aR = 0.25f; x.velDb = 6;
        x.lfoShape = L_TRI; x.lfoRate = 0.09f; x.lfoCutSt = 6;
        x.ens = 0.5f; x.echoBeats = 0.5f; x.echoLp = 4500;
        x.revSize = 1.2f; x.revRt = 3.5f; x.revPre = 0.02f; x.revDamp = 5500; x.revWet = 0.24f; x.revLow = 200;
        x.kDrv = 0.30f; x.kEch = 0.25f;
        x.mwCutSt = 24;
        x.trimDb = -4.0f; x.levelDb = 1.7f; }
    { Patch& x = *p++;   // Riff Layer: bright wall of saws to double a guitar riff
        x.name = "Riff Layer"; x.cat = "BASS/LEAD"; x.hint = "DOUBLE THE RIFF"; x.mwText = "OPEN + GRIT";
        x.a.type = Osc::SS7; x.a.detune = 0.28f; x.a.mix = 0.6f; x.a.spread = 1.0f; x.a.semi = 12;
        x.b.type = Osc::Saw; x.b.db = -8;
        x.subOct = -1; x.voiceDriveDb = 8;
        x.filt = Filt::Lad12; x.cut = 5000; x.reso = 0.1f; x.kt = 0.3f; x.envSt = 18; x.velSt = 12; x.velEnv = 0.4f;
        x.fA = 0.001f; x.fD = 0.16f; x.fS = 0.35f; x.fR = 0.15f;
        x.aA = 0.002f; x.aD = 0.5f; x.aS = 0.8f; x.aR = 0.07f; x.velDb = 7;
        x.lfoShape = L_SMOOTH; x.lfoRate = 0.8f; x.lfoPitchC = 5; x.lfoCutSt = 3;
        x.heatX = 150; x.heatTone = 9000;
        x.revSize = 0.8f; x.revRt = 1.2f; x.revPre = 0; x.revDamp = 6000; x.revWet = 0.08f; x.revLow = 300;
        x.bend = 12;
        x.kDrv = 0.50f; x.kSub = 0.20f; x.kAir = 0.20f; x.panSpread = 0;
        x.mwCutSt = 14; x.mwHeatDb = 6;
        x.trimDb = -12.0f; x.levelDb = 0.8f; }
    { Patch& x = *p++;   // Red Alert: two-tone siren for the breakdown
        x.name = "Red Alert"; x.cat = "BASS/LEAD"; x.hint = "HOLD C3-C5"; x.mwText = "FASTER ALARM";
        x.mono = true; x.glide = 0.06f; x.bend = 12;
        x.a.type = Osc::Pulse; x.a.pw = 0.25f;
        x.b.type = Osc::Saw2; x.b.detune = 14; x.b.semi = 7; x.b.db = -5;
        x.ring = 0.2f; x.voiceDriveDb = 8;
        x.filt = Filt::SvfBp; x.cut = 1500; x.q = 1.2f; x.kt = 0.7f; x.hp1 = 250;
        x.lfoShape = L_SQR; x.lfoRate = 2.0f; x.lfoPitchC = 150; x.lfoCutSt = 5;
        x.aA = 0.01f; x.aD = 0.3f; x.aS = 1; x.aR = 0.4f; x.velDb = 5;
        x.heatX = 300; x.heatTone = 9000;
        x.echoBeats = 0.5f; x.echoLp = 4500;
        x.revSize = 1.4f; x.revRt = 5; x.revPre = 0.03f; x.revDamp = 5000; x.revWet = 0.28f; x.revLow = 280;
        x.kDrv = 0.55f; x.kEch = 0.35f;
        x.mwLfoRate = 4; x.toneComp = -1.2f;
        x.trimDb = -14.0f; x.levelDb = 0.6f; }
}

const Table& table() { static const Table t; return t; }

} // namespace

const Patch& patch(int i, bool modern) {
    if (i < 0) i = 0;
    if (i >= kNumPatches) i = kNumPatches - 1;
    return modern ? table().m[i] : table().p[i];
}
int patchFromParam(float v) {
    const float x = v * (float)kPatchSteps;
    int s = (int)(x + 0.5f);
    s = s < 0 ? 0 : (s > kPatchSteps ? kPatchSteps : s);
    if ((s & 1) && std::fabs(x - (float)s) < 0.05f) {
        const int p = kNumOldPatches + s / 2;
        if (p < kNumPatches) return p;
    }
    s = (int)(0.5f * x + 0.5f);
    return s < 0 ? 0 : (s >= kNumOldPatches ? kNumOldPatches - 1 : s);
}
float patchToParam(int p) {
    p = p < 0 ? 0 : (p >= kNumPatches ? kNumPatches - 1 : p);
    return (float)(p < kNumOldPatches ? 2 * p : 2 * (p - kNumOldPatches) + 1) / (float)kPatchSteps;
}
const Patch& testPatch(int i) { return table().t[i < 0 ? 0 : (i >= TP_COUNT ? TP_COUNT - 1 : i)]; }

} // namespace epoch
