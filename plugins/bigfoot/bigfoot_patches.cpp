// Bigfoot factory patches. Engine settings are fixed here; the 10 macro
// knobs tweak them relative to these values (0.5 = as designed).
#include <cmath>
#include "bigfoot_engine.h"

namespace bigfoot {

namespace {

OscDef O(int shape, float oct, float cents, float level, float semi = 0) {
    OscDef d;
    d.shape = shape; d.oct = oct; d.cents = cents; d.level = level; d.semi = semi;
    return d;
}
void FE(Patch& p, float a, float d, float s, float r) { p.fa = a; p.fd = d; p.fsus = s; p.fr = r; }
void AE(Patch& p, float a, float d, float s, float r) { p.aa = a; p.ad = d; p.as = s; p.ar = r; }
void F(Patch& p, float fc, float k, float kt, float env) { p.fc = fc; p.k = k; p.kt = kt; p.env = env; }
void vib(Patch& p, float hz, float cents, float fade = 0.15f, float delay = 0) {
    p.lfoShape = LS_SINE; p.lfoHz = hz; p.lfoDest = LD_PITCH; p.lfoDepth = 0; p.lfoMw = cents;
    p.lfoFade = fade; p.lfoDelay = delay; p.mwDest = MW_LFO;
}

struct Table {
    Patch p[kNumPatches];
    Table() {
        int n = 0;
        // ================================================================ BASS
        {   // 1. Fat Bass: the archetypal three-oscillator ladder bass (default)
            Patch& q = p[n++]; q.name = "Fat Bass"; q.cat = "BASS";
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(SAW, 0, 5, 0.85f); q.o[2] = O(SQR, -1, -3, 0.55f);
            q.preDb = 6; F(q, 560, 1.4f, 0.33f, 3.2f);
            FE(q, 1, 280, 0.15f, 150); AE(q, 1, 1000, 1.0f, 90);
            q.drift = 0.4f; q.bassComp = 0.25f; q.velAmp = 0.25f; q.velF = 0.3f; q.kMax = 3.7f;
            q.mode = MONO; q.mwDest = MW_CUTOFF; q.mwAmt = 1.5f;
            q.gainDb = 6.0f;
        }
        {   // 2. Sub Thump: clean, consistent sub for djent / 808 doubling
            Patch& q = p[n++]; q.name = "Sub Thump"; q.cat = "BASS";
            q.o[0] = O(TRI, 0, 0, 1.0f); q.o[1] = O(SQR, 0, 0, 0.3f); q.phaseReset = true;
            q.preDb = 2; F(q, 240, 0.4f, 0.5f, 1.8f);
            FE(q, 0.5f, 120, 0, 80); AE(q, 0.5f, 600, 0.8f, 60);
            q.drift = 0.1f; q.bassComp = 0.3f; q.velAmp = 0.2f; q.velF = 0.2f; q.kMax = 3.7f;
            q.mode = MONO; q.mwDest = MW_GROWL; q.mwAmt = 15; q.asym = 0.5f;   // wheel: post-ladder growl + opens up
            q.envPitch = 5; q.penvMs = 40;   // ENV AMT: pitch "thump" on the attack (+5 st at 12 o'clock)
            q.detSpread = 30;                // DETUNE: square against triangle for a slow beating
            q.gainDb = 7.5f;
        }
        {   // 3. Growl Bass: driven, for riff doubling
            Patch& q = p[n++]; q.name = "Growl Bass"; q.os4 = true; q.cat = "BASS";
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(P30, 0, 7, 0.9f); q.o[2] = O(SAW, 1, -7, 0.6f);
            q.fb = 0.25f; q.hpHz = 40;
            q.preDb = 14; q.postDb = 6; q.asym = 0.5f; F(q, 1100, 2.2f, 0.5f, 2.5f);
            FE(q, 1, 400, 0.4f, 120); AE(q, 1, 800, 1.0f, 80);
            q.drift = 0.3f; q.bassComp = 0.35f; q.kMax = 3.7f; q.driveDefault = 0.6f;
            q.mode = MONO;
            q.lfoShape = LS_SQUARE; q.lfoBeats = 0.25f; q.lfoDest = LD_CUTOFF; q.lfoDepth = 0; q.lfoMw = -1.2f;
            q.lfoUnipolar = true; q.mwDest = MW_LFO;
            q.gainDb = 4.0f;
        }
        {   // 4. Pedal Bass: huge 70s pedal bass for prog and drones
            Patch& q = p[n++]; q.name = "Pedal Bass"; q.cat = "BASS";
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(SAW, 0, 9, 1.0f);
            q.preDb = 5; F(q, 600, 1.2f, 0.33f, 3.5f);
            FE(q, 2, 650, 0.3f, 400); AE(q, 2, 2000, 1.0f, 400);
            q.drift = 0.9f; q.bassComp = 0.2f; q.kMax = 3.7f;
            q.mode = MONO; q.lowPriority = true; vib(q, 5, 15);
            q.gainDb = 5.5f;
        }
        {   // 5. Funk Bass: rubbery "wow" pluck
            Patch& q = p[n++]; q.name = "Funk Bass"; q.cat = "BASS";
            q.o[0] = O(SQR, 0, 0, 1.0f); q.o[1] = O(SAW, 1, 4, 0.6f);
            q.preDb = 4; F(q, 400, 2.8f, 0.33f, 4.0f);
            FE(q, 1, 160, 0, 120); AE(q, 1, 450, 0.6f, 80);
            q.velAmp = 0.3f; q.velF = 0.6f; q.bassComp = 0.2f; q.kMax = 3.7f;
            q.mode = MONO; q.mwDest = MW_CUTOFF; q.mwAmt = 1.0f;
            q.gainDb = 8.5f;
        }
        {   // 6. Night Drive: synthwave octave / arpeggio bass
            Patch& q = p[n++]; q.name = "Night Drive"; q.cat = "BASS";
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(SAW, 0, 6, 0.8f); q.o[2] = O(P15, 1, 0, 0.4f);
            q.preDb = 6; F(q, 900, 2.0f, 0.5f, 2.8f);
            FE(q, 1, 180, 0.1f, 80); AE(q, 1, 400, 0.7f, 70);
            q.kMax = 3.7f; q.bassComp = 0.2f;
            q.mode = MONO; q.dlySend = 0.12f; q.dlyBeats = 0.75f; q.dlyFb = 0.25f;
            q.mwDest = MW_FENVDECAY; q.mwAmt = 2.5f;
            q.gainDb = 9.0f;
        }
        {   // 7. Acid Ladder: squelchy resonant slide bass
            Patch& q = p[n++]; q.name = "Acid Ladder"; q.os4 = true; q.cat = "BASS";
            q.o[0] = O(SAW, 0, 0, 1.0f);
            q.preDb = 3; q.postDb = 8; F(q, 300, 3.5f, 0.5f, 4.0f);
            FE(q, 1, 220, 0, 100); AE(q, 1, 300, 0.9f, 40);
            q.accent = true; q.kMax = 4.15f; q.bassComp = 0.15f; q.velF = 0.3f;
            q.mode = LEGATO; q.glideMs = 60; q.glideLegato = true;
            q.mwDest = MW_RESO; q.mwAmt = 0.4f;
            q.gainDb = 6.0f;
        }
        // ================================================================ LEAD
        {   // 8. Big Lead: the classic three-saw solo lead
            Patch& q = p[n++]; q.name = "Big Lead"; q.cat = "LEAD";
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(SAW, 0, 6, 0.9f); q.o[2] = O(SAW, -1, -4, 0.7f);
            q.preDb = 8; F(q, 1500, 1.4f, 0.67f, 1.5f);
            FE(q, 5, 600, 0.6f, 200); AE(q, 2, 1000, 1.0f, 200);
            q.mode = LEGATO; q.glideMs = 70;
            q.dlySend = 0.15f; q.dlyBeats = 1.0f; q.dlyFb = 0.3f; q.revSend = 0.12f; q.revDecay = 1.8f;
            vib(q, 5.5f, 25, 0.3f);
            q.gainDb = 6.0f;
        }
        {   // 9. Sync Scream: cutting metal lead (osc 1 synced to osc 2)
            Patch& q = p[n++]; q.name = "Sync Scream"; q.os4 = true; q.cat = "LEAD";
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(SAW, 0, 0, 0.4f); q.o[2] = O(SQR, 0, -5, 0.3f);
            q.sync = true; q.syncSemi = 12; q.penvSt = 7; q.penvMs = 250;
            q.preDb = 12; q.postDb = 9; q.asym = 0.4f; F(q, 3000, 0.8f, 1.0f, 1.0f);
            FE(q, 2, 500, 0.5f, 200); AE(q, 2, 1000, 1.0f, 180);
            q.mode = UNISON; q.voices = 3; q.uniCents = 9; q.uniSpread = 0.6f;
            q.glideMs = 40; q.glideLegato = true; q.bendUp = 2; q.bendDown = 12;
            q.dlySend = 0.18f; q.dlyBeats = 0.75f; q.dlyFb = 0.35f; q.ping = true;
            q.revSend = 0.15f; q.revDecay = 2.0f;
            q.mwDest = MW_SYNC; q.mwAmt = 12;
            q.gainDb = 2.0f;
        }
        {   // 10. Prog Solo: singing 70s keyboard-hero lead
            Patch& q = p[n++]; q.name = "Prog Solo"; q.cat = "LEAD";
            q.o[0] = O(SQR, 0, 0, 1.0f); q.o[1] = O(SAW, 0, 3, 0.8f); q.o[2] = O(TRI, 1, 0, 0.3f);
            q.preDb = 5; F(q, 900, 2.2f, 0.67f, 2.0f);
            FE(q, 30, 900, 0.5f, 300); AE(q, 5, 1000, 1.0f, 250);
            q.mode = LEGATO; q.glideMs = 120;
            q.revSend = 0.20f; q.revDecay = 2.4f;
            vib(q, 5, 30, 0.3f, 0.4f);
            q.gainDb = 6.0f;
        }
        {   // 11. Fifth Lead: parallel-fifths prog / fanfare lead
            Patch& q = p[n++]; q.name = "Fifth Lead"; q.cat = "LEAD";
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(SAW, 0, 3, 0.8f, 7); q.o[2] = O(SAW, -1, 0, 0.6f);
            q.preDb = 8; F(q, 1100, 1.6f, 0.67f, 1.8f);
            FE(q, 3, 500, 0.5f, 200); AE(q, 2, 1000, 1.0f, 220);
            q.mode = LEGATO; q.glideMs = 60;
            q.dlySend = 0.15f; q.dlyBeats = 1.5f; q.dlyFb = 0.3f; q.revSend = 0.15f; q.revDecay = 2.0f;
            vib(q, 5.5f, 20);
            q.gainDb = 6.5f;
        }
        {   // 12. Whistle: pure, resonant, near-sine lead
            Patch& q = p[n++]; q.name = "Whistle"; q.cat = "LEAD";
            q.o[0] = O(TRI, 0, 0, 1.0f); q.o[1] = O(TRI, 1, 0, 0.3f);
            F(q, 523, 3.6f, 1.0f, 0.5f);
            FE(q, 5, 500, 0.5f, 300); AE(q, 15, 1000, 1.0f, 300);
            q.kMax = 4.15f; q.bassComp = 0.3f;
            q.mode = LEGATO; q.glideMs = 50;
            q.dlySend = 0.20f; q.dlyBeats = 1.5f; q.dlyFb = 0.3f; q.revSend = 0.25f; q.revDecay = 2.5f;
            vib(q, 6, 20);
            q.gainDb = 3.5f;
        }
        {   // 13. Thick Mono: wide unison lead
            Patch& q = p[n++]; q.name = "Thick Mono"; q.os4 = true; q.cat = "LEAD";
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(SAW, 0, 5, 0.9f); q.o[2] = O(P30, -1, 0, 0.5f);
            q.mode = UNISON; q.voices = 4; q.uniCents = 12; q.uniSpread = 0.8f;
            q.preDb = 10; F(q, 1800, 1.0f, 0.67f, 1.2f);
            FE(q, 10, 800, 0.6f, 300); AE(q, 3, 1000, 1.0f, 300);
            q.glideMs = 60; q.glideLegato = true;
            q.revSend = 0.18f; q.revDecay = 2.2f;
            q.mwDest = MW_CUTOFF; q.mwAmt = 1.0f;
            q.gainDb = 4.0f;
        }
        // ================================================================ BRASS
        {   // 14. Poly Brass: 80s poly brass
            Patch& q = p[n++]; q.name = "Poly Brass"; q.cat = "BRASS";
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(SAW, 0, 7, 0.9f); q.o[2] = O(P30, 0, -4, 0.6f);
            q.preDb = 4; F(q, 900, 0.6f, 0.67f, 2.6f);
            FE(q, 60, 500, 0.55f, 300); AE(q, 25, 1000, 1.0f, 350);
            q.velAmp = 0.4f; q.velF = 0.5f; q.drift = 0.6f;
            q.mode = POLY; q.voices = 8;
            q.chorus = 0.20f; q.chorusHz = 0.5f; q.revSend = 0.18f; q.revDecay = 2.0f;
            vib(q, 5, 12);
            q.gainDb = -1.0f;
        }
        {   // 15. Brass Stab: short, bright stab for riffs and hits
            Patch& q = p[n++]; q.name = "Brass Stab"; q.cat = "BRASS";
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(SAW, 0, 6, 1.0f);
            q.preDb = 6; F(q, 700, 0.8f, 0.67f, 3.0f);
            FE(q, 3, 260, 0.2f, 180); AE(q, 2, 400, 0.4f, 180);
            q.velAmp = 0.4f; q.velF = 0.6f;
            q.mode = POLY; q.voices = 8;
            q.revSend = 0.22f; q.revDecay = 1.6f;
            q.mwDest = MW_CUTOFF; q.mwAmt = 1.0f;
            q.gainDb = 2.1f;
        }
        // ================================================================ KEYS
        {   // 16. Poly Keys: soft synth electric piano
            Patch& q = p[n++]; q.name = "Poly Keys"; q.cat = "KEYS";
            q.o[0] = O(P30, 0, 0, 1.0f); q.o[1] = O(TRI, 1, 0, 0.5f);
            F(q, 900, 0.5f, 1.0f, 2.0f); q.lp12 = true;
            FE(q, 1, 900, 0.2f, 400); AE(q, 1, 2200, 0, 400);
            q.velAmp = 0.6f; q.velF = 0.5f; q.kMax = 3.7f;
            q.mode = POLY; q.voices = 8;
            q.chorus = 0.30f; q.revSend = 0.18f; q.revDecay = 1.8f;
            q.lfoShape = LS_SINE; q.lfoHz = 5; q.lfoDest = LD_AMP; q.lfoMw = 0.4f; q.mwDest = MW_LFO;
            q.gainDb = 0.2f;
        }
        {   // 17. Square Organ: buzzy square organ
            Patch& q = p[n++]; q.name = "Square Organ"; q.cat = "KEYS";
            q.o[0] = O(SQR, 0, 0, 1.0f); q.o[1] = O(SQR, 1, 0, 0.7f); q.o[2] = O(SQR, -1, 0, 0.5f);
            F(q, 3000, 0.2f, 1.0f, 0); q.lp12 = true;
            FE(q, 1, 300, 0, 100);   // only used when ENV AMT adds an envelope
            AE(q, 2, 1000, 1.0f, 40);
            q.velAmp = 0; q.velF = 0; q.kMax = 3.7f;
            q.mode = POLY; q.voices = 8;
            q.chorus = 0.40f; q.chorusHz = 0.8f;
            vib(q, 6.5f, 10);
            q.gainDb = -5.5f;
        }
        {   // 18. Funk Clav: percussive, bright key
            Patch& q = p[n++]; q.name = "Funk Clav"; q.cat = "KEYS";
            q.o[0] = O(P15, 0, 0, 1.0f); q.o[1] = O(P30, 0, 2, 0.4f);
            F(q, 1200, 2.5f, 1.0f, 2.5f);
            FE(q, 1, 120, 0, 60); AE(q, 1, 300, 0.1f, 60);
            q.velAmp = 0.6f; q.velF = 0.6f; q.kMax = 3.7f;
            q.mode = POLY; q.voices = 8;
            q.lfoShape = LS_TRI; q.lfoBeats = 0.5f; q.lfoDest = LD_CUTOFF; q.lfoMw = 1.0f; q.mwDest = MW_LFO;
            q.gainDb = 6.5f;
        }
        // ================================================================ PAD
        {   // 19. Warm Pad: slow, warm poly pad
            Patch& q = p[n++]; q.name = "Warm Pad"; q.cat = "PAD";
            q.o[0] = O(SAW, 0, -8, 1.0f); q.o[1] = O(SAW, 0, 8, 1.0f); q.o[2] = O(SAW, -1, 0, 0.4f);
            F(q, 900, 0.8f, 0.5f, 1.0f);
            FE(q, 900, 2000, 0.6f, 1800); AE(q, 700, 2000, 0.85f, 1800);
            q.lfoShape = LS_TRI; q.lfoHz = 0.25f; q.lfoDest = LD_CUTOFF; q.lfoDepth = 0.3f;
            q.drift = 0.7f; q.velAmp = 0.2f; q.velF = 0.2f;
            q.mode = POLY; q.voices = 8;
            q.chorus = 0.45f; q.revSend = 0.35f; q.revDecay = 3.2f;
            q.mwDest = MW_CUTOFF; q.mwAmt = 1.5f;
            q.gainDb = 1.5f;
        }
        {   // 20. Dark Strings: ensemble string pad for metal intros
            Patch& q = p[n++]; q.name = "Dark Strings"; q.cat = "PAD";
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(SAW, 0, 11, 1.0f); q.hpHz = 150;
            F(q, 1600, 0.3f, 0.67f, 0);
            FE(q, 400, 1500, 0.4f, 1200);   // only used when ENV AMT adds an envelope
            AE(q, 350, 1000, 1.0f, 1200);
            q.velAmp = 0.2f; q.velF = 0.2f; q.drift = 0.6f;
            q.mode = POLY; q.voices = 8;
            q.chorus = 0.50f; q.chorusMs = 3.0f; q.chorusHz = 0.6f; q.revSend = 0.40f; q.revDecay = 3.5f;
            vib(q, 5.5f, 8);
            q.gainDb = -1.5f;
        }
        {   // 21. Slow Sweep: cinematic evolving swell
            Patch& q = p[n++]; q.name = "Slow Sweep"; q.cat = "PAD";
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(SAW, 0, 7, 0.9f); q.noise = 0.1f;
            F(q, 300, 2.6f, 0.33f, 3.0f);
            FE(q, 4000, 6000, 0.3f, 3000); AE(q, 1200, 1000, 1.0f, 3000);
            q.lfoShape = LS_TRI; q.lfoBeats = 8.0f; q.lfoDest = LD_CUTOFF; q.lfoDepth = 0.5f; q.lfoMw = 1.0f;
            q.mwDest = MW_LFO; q.velAmp = 0.2f; q.velF = 0.2f;
            q.mode = POLY; q.voices = 8;
            q.dlySend = 0.25f; q.dlyBeats = 1.0f; q.dlyFb = 0.4f; q.ping = true;
            q.revSend = 0.45f; q.revDecay = 4.5f;
            q.gainDb = -1.0f;
        }
        // ================================================================ PLUCK / FX
        {   // 22. Seq Pluck: rhythmic poly pluck
            Patch& q = p[n++]; q.name = "Seq Pluck"; q.cat = "PLUCK/FX";
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(SQR, 0, 5, 0.7f);
            F(q, 600, 2.0f, 0.67f, 3.0f);
            FE(q, 1, 140, 0, 200); AE(q, 2, 350, 0, 200);
            q.velAmp = 0.4f; q.velF = 0.5f; q.kMax = 3.7f;
            q.mode = POLY; q.voices = 8;
            q.dlySend = 0.30f; q.dlyBeats = 0.75f; q.dlyFb = 0.4f; q.ping = true;
            q.revSend = 0.15f; q.revDecay = 2.0f;
            q.mwDest = MW_DECAY; q.mwAmt = 3.0f;
            q.gainDb = 6.2f;
        }
        {   // 23. Laser Zap: sci-fi zaps in one key hit
            Patch& q = p[n++]; q.name = "Laser Zap"; q.cat = "PLUCK/FX";
            q.o[0] = O(TRI, 0, 0, 1.0f); q.penvSt = 36; q.penvMs = 120;
            F(q, 400, 4.1f, 1.0f, 4.0f);
            FE(q, 0.5f, 150, 0, 150); AE(q, 3.0f, 400, 0, 300);   // 3 ms attack: no onset spike
            q.kMax = 4.15f;
            q.mode = POLY; q.voices = 4; q.polyNorm = true;
            q.dlySend = 0.25f; q.dlyBeats = 0.25f; q.dlyFb = 0.4f;
            q.mwDest = MW_PENVTIME; q.mwAmt = 2.0f;
            q.gainDb = 17.0f;
        }
        {   // 24. Wind Riser: noise riser / whoosh for intros and transitions
            Patch& q = p[n++]; q.name = "Wind Riser"; q.cat = "PLUCK/FX";
            q.noise = 1.0f; q.postDb = 6; q.asym = 0.3f; q.hpHz = 40;
            F(q, 300, 3.4f, 1.0f, 3.5f);
            FE(q, 2500, 3000, 0.4f, 2500); AE(q, 800, 1000, 1.0f, 2500);
            q.lfoShape = LS_TRI; q.lfoBeats = 2.0f; q.lfoDest = LD_PAN; q.lfoDepth = 0.6f;
            q.mode = MONO; q.kMax = 4.15f; q.velAmp = 0.2f; q.velF = 0.2f;
            q.dlySend = 0.20f; q.dlyBeats = 1.0f; q.dlyFb = 0.4f; q.ping = true;
            q.revSend = 0.45f; q.revDecay = 4.0f;
            q.mwDest = MW_CUTOFF; q.mwAmt = 2.5f;
            q.gainDb = 5.5f;
        }
        // ================================================================ added in 1.1 (append only)
        {   // 25. Drop Tune: picked metal bass that is heard behind down-tuned guitars
            Patch& q = p[n++]; q.name = "Drop Tune"; q.cat = "BASS"; q.os4 = true;
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(P30, 0, 6, 0.8f); q.o[2] = O(SAW, 1, -5, 0.35f);
            q.fb = 0.15f; q.preDb = 9; q.postDb = 8; q.asym = 0.7f; F(q, 2000, 1.0f, 0.25f, 1.6f);
            FE(q, 0.5f, 220, 0.35f, 60); AE(q, 0.5f, 900, 0.9f, 45);
            q.drift = 0.15f; q.bassComp = 0.35f; q.kMax = 3.7f; q.velAmp = 0.2f; q.velF = 0.5f; q.phaseReset = true;
            q.snap = 0.25f; q.edge = 0.6f; q.sub = 0.5f;
            q.mode = MONO; q.mwDest = MW_CUTOFF; q.mwAmt = 1.0f;
            q.gainDb = 2.0f;
        }
        {   // 26. Dread Reese: two saws grinding against each other, slow two-bar sweep
            Patch& q = p[n++]; q.name = "Dread Reese"; q.cat = "BASS"; q.os4 = true;
            q.o[0] = O(SAW, 0, -16, 1.0f); q.o[1] = O(SAW, 0, 16, 1.0f); q.o[2] = O(TRI, 0, 0, 0.7f);
            q.preDb = 8; q.postDb = 8; q.asym = 0.4f; F(q, 1500, 1.2f, 0.3f, 0.6f);
            FE(q, 5, 900, 0.5f, 200); AE(q, 3, 1000, 1.0f, 120);
            q.drift = 0.5f; q.bassComp = 0.3f; q.kMax = 3.7f; q.velAmp = 0.15f;
            q.mode = LEGATO; q.glideMs = 80; q.glideLegato = true;
            q.lfoShape = LS_TRI; q.lfoBeats = 8; q.lfoDest = LD_CUTOFF; q.lfoDepth = 0.45f; q.lfoMw = 1.0f; q.mwDest = MW_LFO;
            q.sub = 0.7f; q.edge = 0.3f;
            q.gainDb = 2.6f;
        }
        {   // 27. Stomp 808: long pitch-dropping sub hit
            Patch& q = p[n++]; q.name = "Stomp 808"; q.cat = "BASS";
            q.o[0] = O(TRI, 0, 0, 1.0f); q.phaseReset = true; q.envPitch = 19; q.penvMs = 45;
            q.preDb = 6; q.postDb = 5; q.asym = 0.3f; F(q, 420, 0.1f, 0.4f, 2.2f);
            FE(q, 0.5f, 60, 0, 60); AE(q, 0.5f, 1600, 0, 160);
            q.drift = 0; q.bassComp = 0.3f; q.kMax = 3.0f; q.velAmp = 0.25f; q.detSpread = 30; q.snap = 0.35f;
            q.mode = MONO; q.mwDest = MW_GROWL; q.mwAmt = 15;
            q.gainDb = 9.9f;
        }
        {   // 28. Sasquatch: wide unison bass with a mono floor
            Patch& q = p[n++]; q.name = "Sasquatch"; q.cat = "BASS"; q.os4 = true;
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(SAW, 0, 7, 0.9f); q.o[2] = O(SQR, -1, 0, 0.6f);
            q.mode = UNISON; q.voices = 3; q.uniCents = 11; q.uniSpread = 0.7f;
            // searched for: level, lows, mids and width of riffs from C1, E1 and E2 like the average of random phases, and lows
            // that grow over the whole travel of SUB
            static const float ph[3][3] = {{0.02f, 0.90f, 0.80f}, {0.58f, 0.82f, 0.51f}, {0.38f, 0.03f, 0.69f}};
            q.startPhases = ph;
            q.fb = 0.2f; q.preDb = 10; q.postDb = 7; q.asym = 0.4f; F(q, 1300, 1.3f, 0.35f, 2.2f);
            FE(q, 1, 350, 0.3f, 120); AE(q, 1, 1000, 1.0f, 90);
            q.bassComp = 0.35f; q.kMax = 3.7f; q.mwDest = MW_CUTOFF; q.mwAmt = 1.3f; q.sub = 0.6f; q.edge = 0.25f;
            q.gainDb = 4.3f;
        }
        {   // 29. Moss Acid: hold one key, WALK plays the line. Accents get louder and brighter.
            Patch& q = p[n++]; q.name = "Moss Acid"; q.cat = "BASS"; q.os4 = true;
            q.o[0] = O(SQR, 0, 0, 1.0f); q.o[1] = O(SAW, 0, 4, 0.6f);
            q.preDb = 4; q.postDb = 8; q.asym = 0.4f; F(q, 260, 3.6f, 0.4f, 3.4f);
            FE(q, 0.5f, 240, 0, 100); AE(q, 0.5f, 320, 0.85f, 40);
            q.accent = true; q.accEnv = 1.5f; q.accDec = 0.75f; q.accDb = 2.5f; q.kMax = 4.15f; q.bassComp = 0.2f; q.velF = 0.3f;
            q.velAmp = 0.35f; q.detSpread = 22;
            q.mode = LEGATO; q.glideMs = 55; q.glideLegato = true;
            q.dlySend = 0.20f; q.dlyBeats = 0.75f; q.dlyFb = 0.35f; q.ping = true; q.duck = 6;
            q.mwDest = MW_CUTOFF; q.mwAmt = 1.8f; q.walk = 6; q.sub = 0.35f;
            q.gainDb = 4.8f;
        }
        {   // 30. Campfire: soft lead, vibrato grows into held notes
            Patch& q = p[n++]; q.name = "Campfire"; q.cat = "LEAD";
            q.o[0] = O(TRI, 0, 0, 1.0f); q.o[1] = O(SHARK, 0, 5, 0.6f); q.noise = 0.02f;
            q.preDb = 4; F(q, 1300, 1.0f, 0.8f, 1.2f); FE(q, 25, 700, 0.5f, 250); AE(q, 8, 1000, 1.0f, 220);
            q.mode = LEGATO; q.glideMs = 90; q.velF = 0.6f;
            q.dlySend = 0.20f; q.dlyBeats = 0.75f; q.dlyFb = 0.35f; q.ping = true; q.revSend = 0.28f; q.revDecay = 2.6f; q.duck = 7;
            vib(q, 5.2f, 22, 0.5f, 0.35f); q.lfoDepth = 5;
            q.gainDb = 7.1f;
        }
        {   // 31. Timberwolf: saturated solo lead with bite and a ducked echo
            Patch& q = p[n++]; q.name = "Timberwolf"; q.cat = "LEAD"; q.os4 = true;
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(P30, 0, 8, 0.9f); q.o[2] = O(SQR, -1, -4, 0.35f);
            q.mode = UNISON; q.voices = 2; q.uniCents = 7; q.uniSpread = 0.5f;
            q.fb = 0.3f; q.hpHz = 90; q.preDb = 14; q.postDb = 10; q.asym = 0.6f; F(q, 2100, 1.9f, 0.6f, 1.2f);
            FE(q, 4, 450, 0.55f, 200); AE(q, 2, 1000, 1.0f, 160); q.snap = 0.3f; q.edge = 0.45f; q.velF = 0.5f;
            q.glideMs = 45; q.glideLegato = true;
            q.dlySend = 0.34f; q.dlyBeats = 0.75f; q.dlyFb = 0.38f; q.ping = true; q.revSend = 0.22f; q.revDecay = 1.8f; q.duck = 9;
            vib(q, 5.8f, 35, 0.2f);
            q.gainDb = 3.0f;
        }
        {   // 32. Owl Call: one pure sine-like voice, the filter sings the note itself
            Patch& q = p[n++]; q.name = "Owl Call"; q.cat = "LEAD";
            q.o[0] = O(TRI, 0, 0, 1.0f); q.noise = 0.05f;
            F(q, 350, 3.0f, 1.0f, 0.25f);
            FE(q, 20, 500, 0.4f, 300); AE(q, 20, 1000, 1.0f, 280);
            q.kMax = 3.9f; q.bassComp = 0.5f; q.drift = 0.2f;
            q.mode = LEGATO; q.glideMs = 85;
            q.dlySend = 0.22f; q.dlyBeats = 1.5f; q.dlyFb = 0.35f; q.ping = true; q.revSend = 0.35f; q.revDecay = 3.2f; q.duck = 5;
            vib(q, 5.4f, 28, 0.4f, 0.25f); q.lfoDepth = 4;
            q.gainDb = -0.3f;
        }
        {   // 33. Power Riff: wide driven keys for fifths and octaves
            Patch& q = p[n++]; q.name = "Power Riff"; q.cat = "KEYS"; q.os4 = true;
            q.o[0] = O(SAW, 0, 0, 1.0f); q.o[1] = O(SAW, 0, 8, 0.9f); q.o[2] = O(SQR, -1, 0, 0.5f);
            q.preDb = 10; q.postDb = 12; q.asym = 0.5f; F(q, 1900, 0.9f, 0.4f, 1.4f);
            FE(q, 0.5f, 200, 0.4f, 60); AE(q, 0.5f, 700, 0.8f, 50); q.velF = 0.5f; q.snap = 0.3f; q.edge = 0.35f;
            q.mode = POLY; q.voices = 5; q.polySpread = 1.0f; q.kMax = 3.7f; q.mwDest = MW_CUTOFF; q.mwAmt = 1.0f;
            q.gainDb = -0.5f;
        }
        {   // 34. Taiga: wide, cold pad; twelve voices, so chord changes overlap
            Patch& q = p[n++]; q.name = "Taiga"; q.cat = "PAD";
            q.o[0] = O(P30, 0, -7, 1.0f); q.o[1] = O(SAW, 0, 7, 0.7f); q.o[2] = O(TRI, 1, 3, 0.4f); q.noise = 0.05f;
            q.lp12 = true; F(q, 800, 1.2f, 0.6f, 1.4f); FE(q, 1600, 3000, 0.5f, 2500); AE(q, 900, 1000, 1.0f, 2400);
            q.lfoShape = LS_SINE; q.lfoHz = 0.13f; q.lfoDest = LD_CUTOFF; q.lfoDepth = 0.5f; q.drift = 0.9f; q.velAmp = 0.2f; q.hpHz = 90;
            q.mode = POLY; q.voices = 12; q.polySpread = 0.9f; q.chorus = 0.45f; q.chorusHz = 0.35f; q.chorusMs = 2.5f;
            q.revSend = 0.45f; q.revDecay = 5.0f; q.mwDest = MW_CUTOFF; q.mwAmt = 1.5f;
            q.gainDb = -4.7f;
        }
        {   // 35. Pine Pluck: bright, forward pluck at the level of the other patches
            Patch& q = p[n++]; q.name = "Pine Pluck"; q.cat = "PLUCK/FX";
            q.o[0] = O(P30, 0, -4, 1.0f); q.o[1] = O(SAW, 0, 6, 0.8f); q.o[2] = O(TRI, 1, 0, 0.35f);
            q.preDb = 5; q.postDb = 6; q.asym = 0.3f; F(q, 750, 1.6f, 0.8f, 3.2f);
            FE(q, 0.5f, 190, 0.05f, 220); AE(q, 1, 520, 0.12f, 320); q.snap = 0.45f;
            q.velAmp = 0.35f; q.velF = 0.5f; q.kMax = 3.7f;
            q.mode = POLY; q.voices = 8; q.polySpread = 0.8f;
            q.dlySend = 0.36f; q.dlyBeats = 0.75f; q.dlyFb = 0.42f; q.ping = true; q.revSend = 0.2f; q.revDecay = 2.4f; q.duck = 6;
            q.mwDest = MW_DECAY; q.mwAmt = 3.0f;
            q.gainDb = 3.8f;
        }
        {   // 36. Avalanche: riser locked to the tempo (four bars, ATTACK halves / doubles), holds at the top
            Patch& q = p[n++]; q.name = "Avalanche"; q.cat = "PLUCK/FX";
            q.o[0] = O(SAW, 0, -14, 0.7f); q.o[1] = O(SAW, 0, 14, 0.7f); q.o[2] = O(SAW, 1, 5, 0.4f); q.noise = 0.55f;
            q.riseBeats = 16; q.riseSt = 12;
            q.preDb = 6; q.postDb = 6; q.asym = 0.3f; q.hpHz = 60; F(q, 390, 1.8f, 0.3f, 4.9f);
            FE(q, 1000, 1000, 1.0f, 500); AE(q, 1000, 1000, 1.0f, 350);
            q.mode = MONO; q.velAmp = 0.2f; q.velF = 0; q.drift = 0.8f;
            q.dlySend = 0.15f; q.dlyBeats = 0.5f; q.dlyFb = 0.4f; q.ping = true; q.revSend = 0.35f; q.revDecay = 3.0f;
            q.lfoShape = LS_TRI; q.lfoBeats = 1; q.lfoDest = LD_CUTOFF; q.lfoDepth = 0; q.lfoMw = 1.2f; q.mwDest = MW_LFO;
            q.gainDb = 4.5f;
        }
    }
};

const Table& table() { static const Table t; return t; }

} // namespace

const Patch& patch(int i) {
    if (i < 0) i = 0;
    if (i >= kNumPatches) i = kNumPatches - 1;
    return table().p[i];
}

int patchIndexFromParam(float v) {
    int s = (int)(v * (float)kPatchSteps + 0.5f);
    s = s < 0 ? 0 : (s > kPatchSteps ? kPatchSteps : s);
    if (s % 4 == 2) {
        const int p = kNumOldPatches + s / 4;
        if (p < kNumPatches) return p;
    }
    const int p = (s + 2) / 4;   // nearest old patch, as version 1.0 rounded it
    return p < kNumOldPatches ? p : kNumOldPatches - 1;
}
float patchToParam(int p) {
    if (p < 0) p = 0;
    if (p >= kNumPatches) p = kNumPatches - 1;
    const int s = p < kNumOldPatches ? 4 * p : 4 * (p - kNumOldPatches) + 2;
    return (float)s / (float)kPatchSteps;
}

// ------------------------------------------------------------------ WALK
// Only unisons, octaves, fifths, fourths and sevenths: right over major and minor alike.
const WalkPattern& walkPattern(int i) {
    static const WalkPattern w[kNumWalks] = {
        {"OFF", 1.0f, 1, {}},
        // even sixteenths, the beat a little stronger
        {"PULSE", 0.25f, 4, {{0, 62, 1}, {0, 55, 0}, {0, 62, 0}, {0, 55, 0}}},
        // eighths, root and octave
        {"OCTAVE", 0.5f, 2, {{0, 70, 1}, {12, 55, 0}}},
        // eighth and two sixteenths
        {"GALLOP", 0.25f, 4, {{0, 150, 1}, {0, 0, 0}, {0, 65, 0}, {0, 65, 0}}},
        // syncopated 3+3+3+3+2+2 chug
        {"STOMP", 0.25f, 16, {{0, 170, 1}, {0, 0, 0}, {0, 0, 0}, {0, 170, 1}, {0, 0, 0}, {0, 0, 0}, {0, 80, 1}, {0, 60, 0},
                              {0, 0, 0}, {0, 170, 1}, {0, 0, 0}, {0, 0, 0}, {0, 80, 1}, {0, 0, 0}, {12, 70, 0}, {10, 70, 0}}},
        // eighths up through the seventh and back
        {"CLIMB", 0.5f, 8, {{0, 80, 1}, {0, 60, 0}, {5, 70, 0}, {7, 80, 1}, {0, 60, 0}, {10, 80, 1}, {12, 80, 0}, {7, 60, 0}}},
        // sixteenths with slides (gate above 100 %) and accents
        {"ACID", 0.25f, 16, {{0, 60, 1}, {0, 50, 0}, {12, 110, 0}, {0, 50, 0}, {0, 60, 1}, {10, 110, 0}, {12, 60, 0}, {0, 0, 0},
                             {0, 60, 0}, {0, 110, 1}, {12, 60, 0}, {0, 50, 0}, {7, 110, 1}, {5, 60, 0}, {0, 50, 0}, {-2, 60, 0}}},
        // eighth-note triplets: root, fifth, octave
        {"TRIPLET", 1.0f / 3.0f, 3, {{0, 75, 1}, {7, 60, 0}, {12, 60, 0}}},
        // slow quarter-note steps, one foot after the other
        {"STRIDE", 1.0f, 4, {{0, 60, 1}, {7, 45, 0}, {12, 60, 1}, {7, 45, 0}}},
    };
    return w[i < 0 ? 0 : (i >= kNumWalks ? kNumWalks - 1 : i)];
}
int walkFromParam(float v) {
    const int i = (int)(v * (float)(kNumWalks - 1) + 0.5f);
    return i < 0 ? 0 : (i >= kNumWalks ? kNumWalks - 1 : i);
}

float driveNorm(float g, float A) {
    float x = g * A;
    x = x > 3.0f ? 3.0f : x;
    const float x2 = x * x;
    return A / (x * (27.0f + x2) / (27.0f + 9.0f * x2));
}

float glideMsToKnob(float ms) {
    if (ms <= 0.0f) return 0.0f;
    const float v = 0.02f + 0.98f * std::log(ms / 10.0f) / std::log(300.0f);
    return v < 0.02f ? 0.02f : (v > 1.0f ? 1.0f : v);
}
float glideKnobToMs(float v) {
    if (v < 0.02f) return 0.0f;
    return 10.0f * std::pow(300.0f, (v - 0.02f) / 0.98f);
}

constexpr float kDrivePostDb = 20.0f;   // post drive added at DRIVE 100 % on top of the patch's own

// ------------------------------------------------------------------ knob curves
namespace {
bool dryPatch(const Patch& P) { return P.revSend <= 0 && P.dlySend <= 0 && P.chorus <= 0; }

// The DRIVE curve of version 1.0. The bottom half cleans the mixer up (-12 dB of pre drive); the top half adds a
// little more pre drive and, on every patch, up to +20 dB of post-ladder drive (the audible grit / growl: it clips
// the filtered signal, so it adds upper harmonics instead of feeding the ladder a square).
struct DriveSet { float pre, post, agc; };
DriveSet classicDrive(const Patch& P, float m) {
    const float dv = m - 0.5f;
    return {synth::clampf(P.preDb + (dv < 0.0f ? 24.0f * dv : 6.0f * dv), -6.0f, 30.0f),
            P.postDb * 2.0f * m + (dv > 0.0f ? kDrivePostDb * 2.0f * dv : 0.0f), dv > 0.0f ? 2.0f * dv : 0.0f};
}
// Even response: everything below the designed drive (v0) cleans up, everything above it adds. The first dB of post
// drive do little (the signal still fits through the saturator), so they are passed quickly.
DriveSet evenDrive(const Patch& P, float v, float v0) {
    const DriveSet d = classicDrive(P, P.driveDefault), top = classicDrive(P, 1.0f);
    if (v <= v0) {
        const float t = 1.0f - v / v0;
        return {d.pre - t * (d.pre - std::fmax(-6.0f, P.preDb - 12.0f)), d.post - t * d.post, d.agc - t * d.agc};
    }
    const float t = (v - v0) / (1.0f - v0);
    return {d.pre + t * (top.pre - d.pre), d.post + (top.post - d.post) * std::pow(t, std::fmin(1.0f, 0.6f + 0.04f * d.post)), std::fmin(1.0f, d.agc + 2.5f * t)};
}
} // namespace

float factoryKnob(const Patch& P, int macro, bool full) {
    switch (macro) {
    case mGlide: return glideMsToKnob(P.glideMs);
    case mDrive: {
        if (!full) return P.driveDefault;
        const DriveSet d = classicDrive(P, P.driveDefault);
        return synth::clampf(0.10f + 0.02f * (d.pre + d.post), 0.10f, 0.60f);
    }
    case mReso: return !full || P.k >= 1.0f ? 0.5f : std::fmax(0.05f, 0.5f * P.k);
    case mSpace: return full && dryPatch(P) ? 0.0f : 0.5f;
    case mDetune: return full && P.locked() ? 0.0f : 0.5f;
    default: return 0.5f;
    }
}

void computeMacros(const Patch& P, const float* m, bool full, MacroValues& o) {
    using synth::clampf;
    o.cutOct = (m[mCutoff] - 0.5f) * 6.0f;
    const float r = m[mReso], r0 = factoryKnob(P, mReso, full);
    o.k = r < r0 ? P.k * r / r0 : P.k + (P.kMax - P.k) * (r - r0) / (1.0f - r0);
    // ENV AMT: multiplier on the patch amount; patches without an envelope get a bipolar one
    o.envOct = P.env != 0.0f ? P.env * 2.0f * m[mEnvAmt] : 2.5f * (2.0f * m[mEnvAmt] - 1.0f);
    const DriveSet d = full ? evenDrive(P, m[mDrive], factoryKnob(P, mDrive, true)) : classicDrive(P, m[mDrive]);
    o.preDb = d.pre;
    o.gPre = std::pow(10.0f, o.preDb * 0.05f);
    // level-neutral: the DRIVE sweep changes the timbre much more than the loudness
    o.preNorm = driveNorm(o.gPre);
    o.postDb = d.post;
    o.asym = P.asym > 0.0f ? P.asym : 0.25f;
    o.agc = d.agc;
    o.envPitchSt = P.envPitch * 2.0f * m[mEnvAmt];
    o.gPost = std::pow(10.0f, o.postDb * 0.05f);
    o.postNorm = driveNorm(o.gPost, 0.3f);
    o.glideMs = glideKnobToMs(m[mGlide]);
    o.attMul = std::pow(16.0f, 2.0f * m[mAttack] - 1.0f);
    { const float t = m[mAttack] > 0.5f ? 2.0f * m[mAttack] - 1.0f : 0.0f; o.attAdd = 800.0f * t * t; }
    // the attack of most patches is already as short as it can be heard: there the lower half adds a transient
    o.snap = P.snap;
    if (full && P.riseBeats <= 0 && m[mAttack] < 0.5f) {
        const float fast = clampf((60.0f - P.aa) / 50.0f, 0.0f, 1.0f);
        o.snap += (1.0f - P.snap) * (1.0f - 2.0f * m[mAttack]) * fast;
    }
    o.riseBeats = P.riseBeats > 0 ? clampf(P.riseBeats * std::exp2(std::round(8.0f * m[mAttack] - 4.0f)), 1.0f, 128.0f) : 0.0f;
    o.decMul = std::pow(8.0f, 2.0f * m[mDecay] - 1.0f);
    // oscillators in tune: DETUNE starts at the designed sound and uses its whole travel for the second copy
    o.detMul = full && P.locked() ? 1.0f + 1.5f * m[mDetune] : std::pow(2.0f * m[mDetune], 1.32f);
    o.tight = full && P.locked() ? m[mDetune] < 0.01f : o.detMul < 0.05f;
    const float sp = m[mSpace];
    o.revSend = P.revSend * 2.0f * sp;
    o.dlySend = P.dlySend * 2.0f * sp;
    const float fb = full && dryPatch(P) ? sp : (sp > 0.5f ? 2.0f * sp - 1.0f : 0.0f);
    o.revFallback = P.revSend > 0 ? 0.0f : 0.30f * fb;
    o.dlyFallback = P.dlySend > 0 ? 0.0f : 0.20f * fb;
    o.chorusMul = full ? clampf(2.0f * sp, 0.0f, 1.0f) : 1.0f;
    const float v = m[mVolume];
    o.volGain = v >= 0.5f ? std::pow(10.0f, 12.0f * (v - 0.5f) * 0.05f) : (2.0f * v) * (2.0f * v);
}

} // namespace bigfoot
