// Prism factory patches. Engine settings are fixed here; the macro
// knobs tweak them. trimDb values are measured by the test (held triad / bass note at
// velocity 100 -> about -16 LUFS short-term).
#include "prism_patches.h"
#include <cstring>
#include <initializer_list>

namespace prism {
namespace {

void lfo(LfoP& l, LfoShape s, float hz, Dest d0, float a0, Dest d1 = D_NONE, float a1 = 0) {
    l.shape = s; l.hz = hz; l.dest[0] = d0; l.amt[0] = a0; l.dest[1] = d1; l.amt[1] = a1;
}
void mw(ModP& m, Dest d0, float a0, Dest d1 = D_NONE, float a1 = 0) {
    m.dest[0] = d0; m.amt[0] = a0; m.dest[1] = d1; m.amt[1] = a1;
}
Osc saw(int n, float d, float level = 1, float semi = 0) {
    Osc o; o.type = O_SAW; o.n = n; o.detune = d; o.level = level; o.semi = semi; return o;
}
Osc pulse(int n, float d, float w, float level = 1, float semi = 0) {
    Osc o; o.type = O_PULSE; o.n = n; o.detune = d; o.pw = w; o.level = level; o.semi = semi; return o;
}
Osc wt(int table, float pos, int n = 1, float d = 0, float level = 1, float semi = 0) {
    Osc o; o.type = O_WT; o.table = table; o.pos = pos; o.n = n; o.detune = d; o.level = level; o.semi = semi; return o;
}
Env env(float a, float d, float s, float r) { Env e; e.a = a; e.d = d; e.s = s; e.r = r; return e; }
FmOpP op(float ratio, float level, float a, float d, float s, float r, float vsDb = 0, float ksDb = 0, float detCt = 0) {
    FmOpP o; o.ratio = ratio; o.level = level; o.a = a; o.d = d; o.s = s; o.r = r; o.vsDb = vsDb; o.ksDb = ksDb; o.detCt = detCt;
    return o;
}

// The first 26 patches exactly as v1.1 had them: RESPONSE CLASSIC. Never edit these; changes go into FullTable.
struct ClassicTable {
    Patch p[kV11Patches];
    int n = 0;
    Patch& add(const char* name, const char* host, const char* cat) {
        Patch& x = p[n++];
        x.name = name; x.hostName = host; x.cat = cat;
        return x;
    }
    ClassicTable() {
        // ================================================================ LEAD / CHORD
        {   // 1. the classic trance / synthcore wall (default patch)
            Patch& x = add("SUPERSAW", "Supersaw", "LEAD");
            x.a = saw(7, 0.58f); x.a.mix = 0.6f; x.a.hpRatio = 1.0f; x.a.width = 0.8f;
            x.b = saw(7, 0.58f, 0.35f, 12); x.b.hpRatio = 1.0f; x.b.width = 0.8f;
            x.fmode = F_LP24; x.cutoff = 7500; x.res = 0.1f; x.kt = 0.5f; x.envSt = 6; x.velSt = 6;
            x.amp = env(0.002f, 0.3f, 1, 0.45f); x.mod = env(0.001f, 0.6f, 0.6f, 0.5f);
            lfo(x.l1, L_SMOOTH, 0.4f, D_PITCH, 0.14f);
            mw(x.mw, D_VIB, 18);
            x.morph = MO_BLEND;
            x.chorus = 0.2f; x.dlyBeats = 0.75f; x.dlyFb = 0.35f; x.dlyRatio = 0.5f;
            x.revDecay = 3.0f; x.revSize = 0.9f; x.revPre = 0.02f; x.lowCut = 90;
            x.defMotion = 0.3f; x.defSpace = 0.55f;
        }
        {   // 2. octave-stacked wall above downtuned guitars
            Patch& x = add("SAW WALL", "Saw Wall", "LEAD");
            x.a = saw(7, 0.66f); x.a.mix = 0.7f; x.a.hpRatio = 1.0f; x.a.width = 0.9f;
            x.b = saw(7, 0.62f, 0.55f, -12); x.b.mix = 0.7f; x.b.hpRatio = 1.0f; x.b.width = 0.9f;
            x.fmode = F_LP12; x.cutoff = 9000; x.kt = 0.3f; x.shelfDb = 2;
            x.amp = env(0.005f, 0.2f, 1, 0.7f); x.mod = env(0.001f, 0.5f, 1, 0.5f);
            lfo(x.l1, L_SINE, 0.2f, D_CUTOFF, 18); x.l1.global = true;
            mw(x.mw, D_CUTOFF, 18);
            x.morph = MO_BLEND;
            x.chorus = 0.3f; x.revDecay = 3.2f; x.revSize = 1.0f; x.revPre = 0.025f; x.lowCut = 160;
            x.preShare = 1.0f;
            x.defMotion = 0.25f; x.defDrive = 0.15f; x.defSpace = 0.5f;
        }
        {   // 3. mono synthcore lead that cuts through guitars
            Patch& x = add("HERO LEAD", "Hero Lead", "LEAD");
            x.vmode = V_LEGATO; x.glide = 0.07f;
            x.a = saw(5, 0.42f); x.a.mix = 0.5f; x.a.phaseReset = true; x.a.width = 0.5f;
            x.b = pulse(3, 0.3f, 0.5f, 0.6f); x.b.width = 0.5f;
            x.fmode = F_LP24; x.cutoff = 4800; x.res = 0.25f; x.kt = 0.7f; x.envSt = 10;
            x.amp = env(0.001f, 0.3f, 1, 0.22f); x.mod = env(0.0005f, 0.4f, 0.5f, 0.3f);
            lfo(x.l1, L_SINE, 5.5f, D_PITCH, 0.4f); x.l1.fade = 0.4f;
            mw(x.mw, D_VIB, 25);
            x.morph = MO_PWM;
            x.dlyBeats = 1.0f; x.dlyFb = 0.25f; x.dlyRatio = 1.0f; x.revDecay = 2.0f; x.revSize = 0.8f; x.lowCut = 200;
            x.preShare = 0.4f;
            x.defMotion = 0.2f; x.defDrive = 0.35f; x.defSpace = 0.4f;
        }
        {   // 4. aggressive wavetable hard-sync lead
            Patch& x = add("SYNC LEAD", "Sync Lead", "LEAD");
            x.vmode = V_LEGATO; x.glide = 0.04f;
            x.a = wt(T_SYNC, 0.35f, 3, 0.3f); x.a.width = 0.5f;
            x.subSemi = -12; x.subLevel = 0.3f;
            x.mod = env(0.0005f, 0.35f, 0.2f, 0.2f); x.meWt = 0.4f;
            x.fmode = F_LP12; x.cutoff = 6000; x.res = 0.15f; x.kt = 0.5f;
            x.amp = env(0.001f, 0.3f, 1, 0.18f);
            lfo(x.l1, L_TRI, 0.5f, D_WTPOS, 0.5f);
            mw(x.mw, D_WTPOS, 0.5f);
            x.morph = MO_WTPOS; x.morphRange = 0.6f;
            x.dlyBeats = 0.5f; x.dlyFb = 0.3f; x.dlyRatio = 1.3f; x.revDecay = 2.0f; x.lowCut = 80;
            x.preShare = 0.2f;
            x.defMotion = 0.3f; x.defDrive = 0.45f; x.defSpace = 0.3f;
        }
        {   // 5. detuned pulse-saw stab with a pitch scoop
            Patch& x = add("RAVE STAB", "Rave Stab", "LEAD");
            x.poly = 8; x.glide = 0.06f; x.bend = 12;
            x.a = pulse(5, 0.6f, 0.35f); x.a.width = 0.7f;
            x.b = saw(3, 0.5f, 1.0f, -12); x.b.width = 0.5f;
            x.pe.from = -5; x.pe.to = 0; x.pe.time = 0.12f; x.pe.exp = true;
            x.fmode = F_LP12; x.cutoff = 3500; x.res = 0.2f; x.kt = 0.5f; x.envSt = 12;
            x.amp = env(0.002f, 0.3f, 1, 0.4f); x.mod = env(0.0005f, 0.25f, 0.3f, 0.4f);
            lfo(x.l1, L_TRI, 1.2f, D_PWM, 0.5f);
            mw(x.mw, D_PITCH, -12);
            x.morph = MO_PWM;
            x.chorus = 0.4f; x.revDecay = 2.5f; x.lowCut = 60;
            x.defMotion = 0.5f; x.defSpace = 0.35f;
        }
        // ================================================================ PLUCK / ARP
        {   // 6. bright short supersaw pluck
            Patch& x = add("TRANCE PLUCK", "Trance Pluck", "PLUCK");
            x.a = saw(7, 0.5f); x.a.phaseReset = true; x.a.width = 0.6f; x.a.hpRatio = 0.5f;
            x.b = pulse(1, 0, 0.5f, 0.3f, 12); x.b.phaseReset = true;
            x.fmode = F_LP24; x.cutoff = 300; x.res = 0.2f; x.kt = 1.0f; x.envSt = 50; x.velSt = 12;
            x.mod = env(0.0005f, 0.5f, 0, 0.4f);
            x.amp = env(0.0005f, 0.9f, 0, 0.35f); x.lenMode = LEN_D;
            lfo(x.l1, L_SINE, 0.3f, D_CUTOFF, 12); x.l1.global = true;
            mw(x.mw, D_ENVAMT, 15);
            x.morph = MO_BLEND; x.velSens = 0.7f;
            x.dlyBeats = 0.75f; x.dlyFb = 0.45f; x.dlyRatio = 1.0f; x.revDecay = 2.6f; x.lowCut = 80;
            x.defMotion = 0.2f; x.defSpace = 0.45f;
        }
        {   // 7. FM glass / mallet pluck
            Patch& x = add("CRYSTAL", "Crystal", "PLUCK");
            x.a.type = O_FM;
            x.fm.alg = 3;
            x.fm.op[0] = op(1.0f, 1.0f, 0, 8, 1, 1);
            x.fm.op[1] = op(3.5f, 2.2f, 0, 0.6f, 0, 0.4f, 12, -2);
            x.fm.op[2] = op(2.0f, 0.4f, 0, 8, 1, 1);
            x.fm.op[3] = op(7.0f, 1.2f, 0, 0.2f, 0, 0.15f, 6, -2);
            x.fm.rs = 2; x.fm.morphMask = 0x0A; x.fm.brightMask = 0x0A; x.fm.lfoMask = 0x02;
            x.amp = env(0.0005f, 2.5f, 0, 0.9f); x.lenMode = LEN_D;
            lfo(x.l1, L_SINE, 5.0f, D_PITCH, 0.3f);
            mw(x.mw, D_FMIDX, 0.8f);
            x.morph = MO_FMIDX; x.velSens = 0.7f;
            x.chorus = 0.15f; x.revDecay = 3.0f; x.revSize = 0.85f; x.lowCut = 60;
            x.defMotion = 0.15f; x.defSpace = 0.45f;
        }
        {   // 8. arpeggiated pluck locked to tempo
            Patch& x = add("TRANCE ARP", "Trance Arp", "PLUCK");
            x.arp = A_UP; x.arpOct = 2; x.arpBeats = 0.25f; x.arpGateMotion = true; x.mwArpOct = true;
            x.a = saw(5, 0.45f); x.a.phaseReset = true; x.a.width = 0.7f; x.a.hpRatio = 0.5f;
            x.b = pulse(1, 0, 0.5f, 0.3f, 12); x.b.phaseReset = true;
            x.fmode = F_LP24; x.cutoff = 300; x.res = 0.2f; x.kt = 1.0f; x.envSt = 54; x.velSt = 12;
            x.mod = env(0.0005f, 0.35f, 0, 0.3f);
            x.amp = env(0.0005f, 0.6f, 0, 0.25f); x.lenMode = LEN_D;
            mw(x.mw, D_CUTOFF, 12);
            x.morph = MO_BLEND; x.velSens = 0.7f;
            x.dlyBeats = 0.75f; x.dlyFb = 0.4f; x.dlyRatio = 1.0f; x.revDecay = 2.4f; x.lowCut = 80;
            x.defMotion = 0.5f; x.defSpace = 0.4f;
        }
        {   // 9. resonant-band wavetable sequence
            Patch& x = add("DIGI SEQ", "Digi Seq", "PLUCK");
            x.arp = A_UPDOWN; x.arpOct = 1; x.arpBeats = 0.25f; x.arpGate = 0.7f;
            x.a = wt(T_DIGI, 0.2f); x.a.phaseReset = true;
            x.subSemi = -12; x.subLevel = 0.25f;
            lfo(x.l1, L_SH, 1, D_WTPOS, 0.8f); x.l1.beats = 0.25f; x.l1.ppqLock = true; x.l1.global = true;
            x.fmode = F_LP12; x.cutoff = 5000; x.res = 0.3f; x.kt = 0.5f;
            x.amp = env(0.001f, 0.2f, 0.3f, 0.15f); x.lenMode = LEN_DR;
            mw(x.mw, D_RES, 0.4f, D_CUTOFF, -12);
            x.morph = MO_WTPOS; x.morphRange = 0.8f;
            x.dlyBeats = 0.5f; x.dlyFb = 0.35f; x.dlyRatio = 0.8f; x.revDecay = 2.0f; x.lowCut = 60;
            x.defMotion = 0.5f; x.defSpace = 0.35f;
        }
        // ================================================================ KEYS
        {   // 10. modern FM electric piano with bark on hard velocity
            Patch& x = add("GLASS KEYS", "Glass Keys", "KEYS");
            x.a.type = O_FM;
            x.fm.alg = 3;
            x.fm.op[0] = op(1.0f, 1.0f, 0, 3.5f, 0.2f, 0.45f);
            x.fm.op[1] = op(1.0f, 1.1f, 0, 4.0f, 0.25f, 0.4f, 10);
            x.fm.op[2] = op(1.0f, 0.5f, 0, 1.5f, 0, 0.4f, 0, 0, 3);
            x.fm.op[3] = op(14.0f, 1.6f, 0, 0.35f, 0, 0.06f, 20, -4);
            x.fm.rs = 3; x.fm.morphMask = 0x08; x.fm.brightMask = 0x0A; x.fm.lfoMask = 0x08;
            x.amp = env(0.0005f, 8.0f, 1, 0.45f); x.lenMode = LEN_DR;
            lfo(x.l1, L_SINE, 4.5f, D_AMP, 0.4f, D_PAN, 0.6f); x.l1.global = true;
            mw(x.mw, D_LFODEPTH, 0.6f);
            x.morph = MO_FMIDX; x.velSens = 0.7f;
            x.chorus = 0.25f; x.revDecay = 2.0f; x.revSize = 0.75f; x.lowCut = 40;
            x.defMotion = 0.0f; x.defSpace = 0.3f;
        }
        {   // 11. Chowning-type inharmonic bell
            Patch& x = add("FM BELL", "FM Bell", "KEYS");
            x.a.type = O_FM;
            x.fm.alg = 2;
            x.fm.op[0] = op(1.0f, 1.0f, 0, 12, 1, 3);
            x.fm.op[1] = op(1.4f, 3.0f, 0, 4.0f, 0, 2.0f, 6);
            x.fm.op[2] = op(3.5f, 0.8f, 0, 0.6f, 0, 0.4f, 6);
            x.fm.op[3] = op(1.0f, 0.0f, 0, 1, 0, 1);
            x.fm.morphMask = 0x02; x.fm.brightMask = 0x06; x.fm.lfoMask = 0x02;
            x.amp = env(0.0005f, 6.0f, 0, 3.0f); x.lenMode = LEN_DR;
            lfo(x.l1, L_SINE, 0.2f, D_PITCH, 0.3f);
            mw(x.mw, D_FMIDX, 1.0f);
            x.morph = MO_FMIDX; x.velSens = 0.5f;
            x.dlyBeats = 1.0f; x.dlyFb = 0.3f; x.dlyRatio = 0.4f; x.revDecay = 4.0f; x.revSize = 0.9f; x.lowCut = 40;
            x.defMotion = 0.1f; x.defSpace = 0.55f;
        }
        {   // 12. bright wavetable stab piano for synthpop chords
            Patch& x = add("DIGI KEYS", "Digi Keys", "KEYS");
            x.a = wt(T_HARM, 0.6f, 2, 0.25f); x.a.width = 0.5f;
            x.b = wt(T_BASIC, 0.3f, 1, 0, 0.3f, 12);
            x.fmode = F_LP12; x.cutoff = 1800; x.kt = 0.8f; x.envSt = 24; x.velSt = 12;
            x.mod = env(0.0005f, 0.6f, 0.2f, 0.4f);
            x.amp = env(0.001f, 0.9f, 0.35f, 0.35f); x.lenMode = LEN_DR;
            lfo(x.l1, L_SINE, 5.0f, D_AMP, 0.5f); x.l1.global = true;
            mw(x.mw, D_LFODEPTH, 0.6f);
            x.morph = MO_WTPOS; x.morphRange = 0.8f; x.velSens = 0.7f;
            x.chorus = 0.25f; x.revDecay = 2.0f; x.revSize = 0.7f; x.lowCut = 50;
            x.defMotion = 0.0f; x.defSpace = 0.3f;
        }
        // ================================================================ PAD
        {   // 13. wide pad with a slowly scanning glass table
            Patch& x = add("GLASS PAD", "Glass Pad", "PAD");
            x.a = wt(T_GLASS, 0.2f, 5, 0.45f); x.a.width = 0.9f;
            x.b = saw(3, 0.4f, 0.35f, -12); x.b.width = 0.6f; x.b.hpRatio = 1.0f;
            x.fmode = F_LP12; x.cutoff = 3000; x.res = 0.1f; x.kt = 0.4f;
            x.amp = env(0.9f, 1.0f, 1, 2.2f); x.lenMode = LEN_R;
            lfo(x.l1, L_SINE, 0.12f, D_WTPOS, 0.7f); x.l1.global = true;
            mw(x.mw, D_WTPOS, 0.5f);
            x.morph = MO_WTPOS; x.velSens = 0.2f;
            x.chorus = 0.35f; x.revDecay = 4.5f; x.revSize = 1.0f; x.revPre = 0.04f; x.lowCut = 60;
            x.defMotion = 0.5f; x.defSpace = 0.65f;
        }
        {   // 14. airy formant pad with breath
            Patch& x = add("HALO CHOIR", "Halo Choir", "PAD");
            x.a = wt(T_VOCAL, 0.1f, 3, 0.35f); x.a.width = 0.8f;
            x.noiseLevel = 0.12f; x.noiseLp = 6000;
            lfo(x.l1, L_TRI, 0.18f, D_WTPOS, 0.6f);
            x.fmode = F_LP12; x.cutoff = 5000; x.kt = 0.3f;
            x.amp = env(0.6f, 1.0f, 1, 2.5f); x.lenMode = LEN_R;
            mw(x.mw, D_WTPOS, 0.6f);
            x.morph = MO_WTPOS; x.morphRange = 0.8f; x.velSens = 0.2f;
            x.chorus = 0.3f; x.revDecay = 4.5f; x.revSize = 1.0f; x.revPre = 0.03f; x.lowCut = 80;
            x.defMotion = 0.5f; x.defSpace = 0.7f;
        }
        {   // 15. evolving cinematic bed
            Patch& x = add("DRIFT PAD", "Drift Pad", "PAD");
            x.a = wt(T_DIGI, 0.0f, 5, 0.5f); x.a.width = 0.9f;
            x.b = wt(T_HARM, 0.5f, 1, 0, 0.3f, 7);
            lfo(x.l1, L_SMOOTH, 0.08f, D_WTPOS, 1.0f, D_CUTOFF, 13);
            x.fmode = F_LP24; x.cutoff = 2200; x.res = 0.25f; x.kt = 0.3f;
            x.amp = env(2.5f, 1.0f, 1, 4.0f); x.lenMode = LEN_R;
            mw(x.mw, D_LFORATE, 2.0f);
            x.morph = MO_WTPOS; x.velSens = 0.2f;
            x.dlyBeats = 1.5f; x.dlyFb = 0.5f; x.dlyRatio = 0.6f; x.revDecay = 5.0f; x.revSize = 1.0f; x.revPre = 0.03f;
            x.lowCut = 50;
            x.defMotion = 0.55f; x.defSpace = 0.75f;
        }
        {   // 16. trance-gated supersaw pad
            Patch& x = add("GATE PAD", "Gate Pad", "PAD");
            x.a = saw(7, 0.58f); x.a.hpRatio = 1.0f; x.a.width = 0.8f;
            x.b = saw(7, 0.58f, 0.35f, 12); x.b.hpRatio = 1.0f; x.b.width = 0.8f;
            x.fmode = F_LP24; x.cutoff = 7500; x.res = 0.1f; x.kt = 0.5f; x.envSt = 6; x.velSt = 6;
            x.amp = env(0.01f, 1.0f, 1, 0.6f); x.mod = env(0.001f, 0.6f, 0.6f, 0.5f);
            lfo(x.l1, L_SINE, 1, D_CUTOFF, 24); x.l1.beats = 2.0f; x.l1.ppqLock = true; x.l1.global = true;
            mw(x.mw, D_CUTOFF, 18);
            x.pump = P_GATE; x.gatePattern = 0xBADB;   // x.xx x.x. xx.x x.xx
            x.morph = MO_BLEND; x.velSens = 0.2f;
            x.chorus = 0.2f; x.dlyBeats = 0.75f; x.dlyFb = 0.3f; x.dlyRatio = 0.5f; x.revDecay = 3.0f; x.revSize = 0.9f;
            x.lowCut = 90;
            x.defMotion = 0.2f; x.defPump = 1.0f; x.defSpace = 0.4f;
        }
        {   // 17. pumped future-bass chord with bloom
            Patch& x = add("FUTURE CHORD", "Future Chord", "PAD");
            x.a = saw(7, 0.6f); x.a.width = 0.9f; x.a.hpRatio = 0.5f;
            x.b = pulse(3, 0.35f, 0.5f, 0.5f); x.b.width = 0.7f;
            x.subSemi = -12; x.subLevel = 0.2f;
            x.fmode = F_LP24; x.cutoff = 1200; x.kt = 0.5f; x.envSt = 30;
            x.mod = env(0.04f, 0.45f, 0.4f, 0.4f);
            x.amp = env(0.005f, 1.0f, 1, 0.35f); x.lenMode = LEN_R;
            lfo(x.l1, L_SINE, 1, D_CUTOFF, 24); x.l1.beats = 0.5f; x.l1.ppqLock = true; x.l1.global = true;
            mw(x.mw, D_LFODEPTH, 0.5f);
            x.pump = P_DUCK4;
            x.morph = MO_PWM; x.velSens = 0.3f;
            x.chorus = 0.3f; x.revDecay = 3.0f; x.revSize = 0.8f; x.lowCut = 40;
            x.defMotion = 0.0f; x.defPump = 0.65f; x.defSpace = 0.5f;
        }
        // ================================================================ BASS
        {   // 18. classic DnB / neuro reese
            Patch& x = add("REESE", "Reese", "BASS");
            x.vmode = V_LEGATO; x.glide = 0.03f;
            x.a = saw(3, 0); x.a.fixedCt = 30; x.a.mix = 0.5f; x.a.hpHz = 100; x.a.width = 0.5f;
            x.subSemi = -12; x.subLevel = 0.7f;
            x.fmode = F_LP24; x.cutoff = 900; x.res = 0.2f; x.kt = 0.3f;
            x.amp = env(0.002f, 0.3f, 1, 0.15f);
            lfo(x.l1, L_SINE, 0.25f, D_CUTOFF, 12);
            mw(x.mw, D_NOTCH, 1.0f, D_LFORATE, 3.0f);
            x.morph = MO_NOTCH; x.velSens = 0.4f;
            x.preShare = 0.4f; x.lowCut = 30; x.monoBass = true; x.revDecay = 1.8f; x.revSize = 0.6f;
            x.defMotion = 0.4f; x.defDrive = 0.4f; x.defSpace = 0.0f;
        }
        {   // 19. FM / wavetable growl
            Patch& x = add("NEURO", "Neuro", "BASS");
            x.vmode = V_LEGATO; x.glide = 0.02f;
            x.a = wt(T_GROWL, 0.3f); x.a.hpHz = 90;
            x.b.type = O_FM; x.b.level = 0.5f; x.b.hpHz = 90;
            x.fm.alg = 0;
            x.fm.op[0] = op(1.0f, 1.0f, 0, 8, 1, 0.2f);
            x.fm.op[1] = op(1.0f, 0.8f, 0, 8, 1, 0.2f);
            x.fm.op[2] = op(2.0f, 1.4f, 0, 8, 1, 0.2f);
            x.fm.op[3] = op(0.5f, 0.6f, 0, 8, 1, 0.2f);
            x.fm.fbRad = 0.6f; x.fm.lfoMask = 0x0E; x.fm.morphMask = 0x0E;
            x.subSemi = -12; x.subLevel = 0.6f;
            lfo(x.l1, L_SAWDN, 1, D_WTPOS, 0.8f, D_FMIDX, 1.3f); x.l1.beats = 0.5f; x.l1.unipolar = true;
            x.fmode = F_LPBP; x.cutoff = 1200; x.res = 0.35f; x.kt = 0.3f;
            x.amp = env(0.001f, 0.3f, 1, 0.12f);
            mw(x.mw, D_LFODIV, 1.0f);
            x.morph = MO_WTPOS; x.velSens = 0.3f;
            x.preShare = 0.2f; x.lowCut = 30; x.monoBass = true; x.revDecay = 1.8f; x.revSize = 0.6f;
            x.defMotion = 0.6f; x.defDrive = 0.6f; x.defSpace = 0.0f;
        }
        {   // 20. tight sine sub + gritty mid click for low-tuned riffs
            Patch& x = add("DJENT SUB", "Djent Sub", "BASS");
            x.vmode = V_MONO; x.bend = 12;
            x.subSemi = 0; x.subLevel = 1.0f;
            x.a = pulse(1, 0, 0.5f, 0.55f); x.a.hpHz = 150; x.a.phaseReset = true;
            x.fmode = F_LP12; x.cutoff = 1100; x.kt = 0.2f; x.envSt = 24; x.velSt = 8;
            x.mod = env(0.0005f, 0.05f, 0, 0.06f);
            x.amp = env(0.0005f, 0.3f, 1, 0.06f); x.lenMode = LEN_R;
            x.pe.from = 7; x.pe.to = 0; x.pe.time = 0.01f;
            lfo(x.l1, L_SINE, 6.0f, D_ALEVEL, 0.8f);
            mw(x.mw, D_ALEVEL, 2.0f);
            x.morph = MO_ALEVEL; x.velSens = 0.4f;
            x.preShare = 0.0f; x.lowCut = 25; x.monoBass = true; x.revDecay = 1.5f; x.revSize = 0.6f;
            x.defMotion = 0.0f; x.defDrive = 0.3f; x.defSpace = 0.0f;
        }
        {   // 21. punchy DX-style synth bass
            Patch& x = add("FM BASS", "FM Bass", "BASS");
            x.vmode = V_MONO;
            x.a.type = O_FM;
            x.fm.alg = 3;
            x.fm.op[0] = op(1.0f, 1.0f, 0, 8, 1, 0.12f);
            x.fm.op[1] = op(1.0f, 3.5f, 0, 0.5f, 0.4f, 0.1f, 18);
            x.fm.op[2] = op(1.0f, 0.5f, 0, 8, 1, 0.12f);
            x.fm.op[3] = op(3.0f, 1.5f, 0, 0.3f, 0.3f, 0.1f, 6);
            x.fm.morphMask = 0x02; x.fm.brightMask = 0x0A; x.fm.lfoMask = 0x02;
            x.amp = env(0.0005f, 0.6f, 0.6f, 0.12f); x.lenMode = LEN_DR;
            lfo(x.l1, L_SINE, 1, D_FMIDX, 0.8f); x.l1.beats = 0.5f; x.l1.ppqLock = true; x.l1.global = true;
            mw(x.mw, D_FMIDX, 1.0f);
            x.morph = MO_FMIDX; x.velSens = 0.5f;
            x.lowCut = 30; x.monoBass = true; x.revDecay = 1.5f; x.revSize = 0.6f;
            x.defMotion = 0.0f; x.defSpace = 0.0f;
        }
        {   // 22. tempo-synced growl wobble
            Patch& x = add("WOBBLE", "Wobble", "BASS");
            x.vmode = V_LEGATO; x.glide = 0.02f;
            x.a = saw(3, 0.35f); x.a.hpHz = 80; x.a.width = 0.4f;
            x.b = wt(T_BASIC, 0.6f, 1, 0, 0.6f);
            x.subSemi = -12; x.subLevel = 0.6f;
            x.fmode = F_LP24; x.cutoff = 300; x.res = 0.45f; x.kt = 0.3f;
            x.amp = env(0.002f, 0.3f, 1, 0.12f);
            lfo(x.l1, L_SINE, 1, D_CUTOFF, 60); x.l1.beats = 0.5f; x.l1.unipolar = true;
            mw(x.mw, D_LFODIV, 1.0f);
            x.morph = MO_WTPOS; x.morphRange = 0.8f; x.velSens = 0.3f;
            x.preShare = 0.3f; x.lowCut = 30; x.monoBass = true; x.revDecay = 1.8f; x.revSize = 0.6f;
            x.defMotion = 0.6f; x.defDrive = 0.5f; x.defSpace = 0.0f;
        }
        // ================================================================ FX
        {   // 23. tempo-synced build-up
            Patch& x = add("RISER", "Riser", "FX");
            x.riseBars = true;
            x.a = saw(7, 0.7f); x.a.width = 1.0f;
            x.noiseLevel = 0.22f; x.noiseLp = 16000;
            x.pe.from = 0; x.pe.to = 12; x.pe.exp = false; x.pe.rise = true;
            x.fmode = F_HP; x.cutoff = 200; x.kt = 0; x.envSt = 50; x.res = 0.15f;
            x.mod = env(4, 0.1f, 1, 3.0f); x.meAmp = 0.85f;
            x.amp = env(0.02f, 1.0f, 1, 3.0f); x.lenMode = LEN_R;
            lfo(x.l1, L_SINE, 0.5f, D_PAN, 1.0f); x.l1.rateEnv = 12; x.l1.global = true;
            mw(x.mw, D_PITCH, 12);
            x.pump = P_GATE; x.gatePattern = 0xAAAA;
            x.morph = MO_NOISE; x.velSens = 0.2f;
            x.dlyBeats = 0.5f; x.dlyFb = 0.4f; x.dlyRatio = 0.5f; x.revDecay = 4.5f; x.revSize = 1.0f; x.lowCut = 60;
            x.defMotion = 0.3f; x.defPump = 0.5f; x.defSpace = 0.6f;
        }
        {   // 24. sub-bass downlifter for breakdowns and drops
            Patch& x = add("SUB DROP", "Sub Drop", "FX");
            x.vmode = V_MONO;
            x.subSemi = 0; x.subLevel = 1.0f;
            x.a = wt(T_BASIC, 0.15f, 1, 0, 0.25f); x.a.hpHz = 120; x.a.phaseReset = true;
            x.pe.from = 0; x.pe.to = -24; x.pe.time = 1.5f; x.pe.exp = true; x.pe.lengthScales = true;
            x.fmode = F_LP12; x.cutoff = 2000; x.kt = 0.5f;
            x.amp = env(0.0005f, 2.0f, 1, 1.8f); x.lenMode = LEN_DR;
            lfo(x.l1, L_SQUARE, 8.0f, D_AMP, 1.0f);
            mw(x.mw, D_PEDEPTH, -12);
            x.morph = MO_ALEVEL; x.velSens = 0.3f;
            x.lowCut = 20; x.monoBass = true; x.revDecay = 2.5f; x.revSize = 0.8f;
            x.defMotion = 0.0f; x.defDrive = 0.35f; x.defSpace = 0.2f;
        }
        // ================================================================ CITY POP (v1.1, appended)
        {   // 25. soft 80s FM tine EP for city-pop ballads: the factory E.PIANO 1 structure (tine
            //     14:1 on its own 1:1 carrier, 1:1 body pair with feedback, carriers detuned against
            //     each other for the slow beating), with the tine and body indices pulled down
            Patch& x = add("SOFT TINE", "Soft Tine EP", "CITY POP");
            x.a.type = O_FM;
            x.fm.alg = 3;
            // levels / times at C4, velocity 100, from the E.PIANO 1 data played at velocity ~70
            // (0.75 dB per level step, OL99 = 4 pi rad, rate 25 + RS3 = 8 dB/s, rate 20 = 4 dB/s ...)
            x.fm.op[0] = op(1.0f, 0.55f, 0, 7.4f, 0, 0.1f, 0, 0, 2.7f);     // tine carrier OP1: 8 dB/s, det +3 (2.7 ct)
            x.fm.op[1] = op(14.0f, 0.35f, 0, 0.47f, 0.125f, 0.1f, 24, -2);  // tine OP2 14:1: 0.19 rad, -18 dB in 140 ms
            x.fm.op[2] = op(1.0f, 1.0f, 0, 14.0f, 0, 0.5f, 0, 0, -3.2f);    // body carriers OP3+OP5: ~4 dB/s, det 0 / -7
            x.fm.op[3] = op(1.0f, 2.1f, 0, 12.0f, 0, 0.5f, 14, -2);         // body OP4+OP6 1:1: 1.5 rad (2.1 max: no J0 null),
                                                                             // -2 dB/oct above C4: rounder top octaves
            x.fm.fbRad = 0.12f;                                              // OP6 feedback 6 (on the smaller pair)
            x.fm.rs = 0.75f;                                                 // RS3: times x0.77 per octave
            x.fm.maxT = 60.0f;                                               // let RS and LENGTH work: C2 body ~24 s
            x.fm.morphMask = 0x02; x.fm.brightMask = 0x0A; x.fm.lfoMask = 0x08;
            x.amp = env(0.0005f, 8.0f, 1, 0.5f); x.lenMode = LEN_DR;       // ops do the DX decay; R4 50 = 0.5 s
            lfo(x.l1, L_SINE, 3.2f, D_PAN, 0.7f, D_AMP, 0.25f); x.l1.global = true;
            mw(x.mw, D_FMIDX, 1.0f);
            x.morph = MO_FMIDX; x.velSens = 0.8f;                           // DX carriers KVS 2 + this: softer = quieter
            x.chorus = 0.35f; x.revDecay = 2.2f; x.revSize = 0.8f; x.lowCut = 40;
            x.defMotion = 0.35f; x.defSpace = 0.35f;
        }
        {   // 26. punchy poly-synth brass stab for city-pop / anime-OP hooks: two-oscillator saw
            //     brass, a filter that opens a little after the amp (the "blat"), a short scoop up
            //     into pitch, and brightness that follows velocity
            Patch& x = add("BRASS STAB", "Brass Stab", "CITY POP");
            x.poly = 8;
            x.a = saw(3, 0.2f); x.a.mix = 0.55f; x.a.width = 0.5f;
            x.b = saw(1, 0, 0.35f, -12);
            x.pe.from = -0.5f; x.pe.to = 0; x.pe.time = 0.05f; x.pe.exp = false;       // lip scoop up into pitch
            x.fmode = F_LP24; x.cutoff = 600; x.res = 0.15f; x.kt = 0.6f; x.envSt = 32; x.velSt = 38;
            x.mod = env(0.04f, 0.35f, 0.4f, 0.15f);   // brightness peaks ~40 ms after the onset (DX BRASS 1: 45 ms)
            x.amp = env(0.005f, 0.45f, 0.55f, 0.16f); x.lenMode = LEN_DR;
            lfo(x.l1, L_SINE, 5.5f, D_PITCH, 0.15f, D_CUTOFF, 6.0f); x.l1.fade = 0.06f;   // vibrato + filter growl
            mw(x.mw, D_CUTOFF, 14);
            x.morph = MO_BLEND; x.velSens = 0.5f;
            x.chorus = 0.2f; x.revDecay = 1.8f; x.revSize = 0.7f; x.lowCut = 70;
            x.defMotion = 0.2f; x.defSpace = 0.3f;
        }
        // output trims (dB), measured by the test: -16 LUFS for a held triad / bass note; transient-heavy
        // plucks / keys sit 0.5-1.5 dB lower so hard 4-note chords stay out of the peak limiter
        static const float kTrim[26] = {
            -2.1f, -1.2f, -0.2f, 3.6f, -8.1f, 5.2f, 1.1f, 5.5f, 9.9f, 1.7f, -5.4f, 6.1f,
            -3.0f, -3.1f, -1.1f, -1.9f, -4.2f, 5.2f, 5.6f, 2.2f, 5.9f, 2.7f, 4.8f, 5.1f,
            1.8f, 1.6f,
        };
        for (int i = 0; i < n; ++i) p[i].trimDb = kTrim[i];
        // v1.2, a repair: a click when a note was struck again while the last one faded. 2.5 ms is the shortest time that
        // brings SUB DROP down to a strike from silence: every ms more takes attack from the repeats.
        for (int i = 0; i < n; ++i)
            for (const char* q : {"SUB DROP", "WOBBLE", "REESE"}) if (!std::strcmp(p[i].name, q)) p[i].restrikeTime = 0.0025f;
    }
};

const ClassicTable& classic() { static const ClassicTable t; return t; }

// start phases per key, see Patch::keySeeds (measured at the default knobs; valid for the detune of these two patches)
static const uint8_t kPluckSeeds[128] = {
    166, 81, 135, 65, 161, 207, 139, 53, 22, 216, 228, 63, 201, 32, 6, 84,
    54, 235, 188, 213, 51, 54, 115, 113, 114, 233, 72, 194, 135, 99, 116, 207,
    76, 247, 116, 1, 162, 3, 189, 127, 212, 218, 156, 181, 115, 229, 33, 118,
    79, 164, 54, 148, 48, 176, 171, 25, 208, 250, 240, 83, 253, 116, 108, 9,
    27, 12, 106, 230, 194, 123, 20, 33, 222, 96, 8, 11, 215, 186, 101, 116,
    238, 73, 50, 92, 144, 33, 210, 141, 253, 124, 207, 249, 99, 22, 73, 4,
    153, 18, 124, 229, 184, 195, 25, 61, 23, 244, 194, 41, 45, 21, 108, 164,
    159, 141, 38, 11, 184, 183, 213, 137, 213, 206, 143, 95, 228, 119, 109, 122,
};
static const uint8_t kArpSeeds[128] = {
    37, 166, 39, 99, 200, 169, 87, 182, 153, 89, 18, 29, 97, 53, 87, 150,
    64, 110, 225, 233, 52, 118, 151, 191, 123, 227, 39, 47, 3, 57, 138, 185,
    141, 28, 119, 223, 130, 188, 50, 156, 39, 99, 145, 222, 107, 57, 189, 20,
    211, 158, 192, 254, 80, 160, 118, 174, 40, 243, 166, 87, 237, 124, 144, 10,
    253, 169, 45, 57, 57, 202, 254, 102, 248, 171, 103, 39, 254, 103, 198, 9,
    55, 91, 16, 109, 206, 126, 180, 15, 183, 4, 5, 193, 75, 76, 189, 111,
    195, 214, 233, 56, 155, 143, 90, 210, 134, 166, 67, 72, 253, 19, 119, 60,
    112, 45, 239, 124, 106, 52, 112, 33, 95, 79, 43, 186, 101, 89, 38, 67,
};

// What a newly loaded patch uses: RESPONSE FULL. The first 26 start as copies of the classic ones and sound the same at
// the default knob positions and velocity 100, except where a line below says so.
struct FullTable {
    static constexpr int kNum = kV11Patches + 11;
    Patch p[kNum];
    int n = 0;
    Patch& at(const char* name) {
        for (int i = 0; i < n; ++i) if (!std::strcmp(p[i].name, name)) return p[i];
        return p[0];
    }
    Patch& add(const char* name, const char* host, const char* cat) {
        Patch& x = p[n++];
        x.name = name; x.hostName = host; x.cat = cat;
        x.full = true;
        return x;
    }
    FullTable() {
        for (; n < kV11Patches; ++n) { p[n] = classic().p[n]; p[n].full = true; }
        refine();
        extend();
        static const float kTrim[kNum - kV11Patches] = {
            -5.6f, 4.0f, 2.8f, 1.4f, -2.3f, 0.6f, 5.0f, 0.4f, -3.2f, 5.9f, 0.8f,
        };
        for (int i = kV11Patches; i < n; ++i) p[i].trimDb = kTrim[i - kV11Patches];
    }

    void refine() {
        // ---- playing strength changes the tone (TOUCH). These did not react at all before:
        for (const char* q : {"SAW WALL", "HERO LEAD", "SYNC LEAD", "RAVE STAB", "DIGI SEQ", "REESE", "NEURO", "WOBBLE", "SUB DROP"}) at(q).touchSt = 26;
        for (const char* q : {"GLASS PAD", "HALO CHOIR", "DRIFT PAD", "FUTURE CHORD", "RISER"}) at(q).touchSt = 16;
        // ... and these had it built in, TOUCH adds more
        for (const char* q : {"TRANCE PLUCK", "CRYSTAL", "TRANCE ARP", "GLASS KEYS", "FM BELL", "DIGI KEYS", "GATE PAD",
                              "DJENT SUB", "FM BASS", "SOFT TINE", "BRASS STAB"}) at(q).defTouch = 0;
        // the opening patch has to answer to the hands. Its filter is almost open, so it takes a long way down to hear it.
        { Patch& x = at("SUPERSAW"); x.touchSt = 50; x.defTouch = 0.5f; }
        // ---- MORPH: on the saw stacks it also goes from focused to wide
        for (const char* q : {"SUPERSAW", "SAW WALL", "TRANCE PLUCK", "TRANCE ARP", "GATE PAD"}) at(q).morphMix = 0.8f;
        // ... and its upper half crossfades into the second layer (body -> air)
        { Patch& x = at("SUPERSAW");     x.morphFade = 1;    x.morphLevelDb = 1.5f; }
        { Patch& x = at("TRANCE PLUCK"); x.morphFade = 0.5f; x.morphLevelDb = 1.0f; x.keySeeds = kPluckSeeds; }
        { Patch& x = at("TRANCE ARP");   x.morphFade = 0.5f; x.morphLevelDb = 2.0f; x.keySeeds = kArpSeeds; }
        { Patch& x = at("GATE PAD");     x.morphFade = 0.5f; x.morphLevelDb = 2.5f; }
        at("REESE").notchStack = true;
        at("DRIFT PAD").defMorph = 0;     // its table starts at 0: the lower half of MORPH did nothing
        at("NEURO").morphLevelDb = 2.5f;
        // ---- SPREAD: mono patches start at 0, so that the whole travel does something
        for (const char* q : {"NEURO", "DJENT SUB", "FM BASS", "SUB DROP"}) { at(q).spreadFromZero = true; at(q).defSpread = 0; }
        at("DIGI SEQ").chorus = 0.12f;    // had no width at all below the centre of SPREAD
        at("FM BELL").chorus = 0.15f;
        // ---- MOTION: a second, wider movement where only a few cents of vibrato moved
        { Patch& x = at("SUPERSAW");  x.l1.dest[1] = D_CUTOFF; x.l1.amt[1] = 14; }
        { Patch& x = at("HERO LEAD"); x.l1.dest[1] = D_CUTOFF; x.l1.amt[1] = 10; }
        { Patch& x = at("CRYSTAL");   x.l1.dest[1] = D_PAN;    x.l1.amt[1] = 0.8f; }
        // ---- stereo noise, wet pump
        at("HALO CHOIR").noiseStereo = true;
        at("RISER").noiseStereo = true;
        at("FUTURE CHORD").pumpWet = 0.5f;
        {   // GATE PAD was SUPERSAW with a gate: now darker, with a glass layer and a filter that opens over a bar
            Patch& x = at("GATE PAD");
            x.a = saw(5, 0.62f); x.a.hpRatio = 1.0f; x.a.width = 0.9f; x.a.mix = 0.7f;
            x.b = wt(T_GLASS, 0.55f, 3, 0.35f, 0.55f, 12); x.b.width = 0.9f;
            x.cutoff = 2600; x.res = 0.3f; x.envSt = 10; x.touchSt = 16; x.defTouch = 0.5f; x.velSt = 0;
            lfo(x.l1, L_TRI, 1, D_CUTOFF, 30, D_WTPOS, 0.5f); x.l1.beats = 4.0f; x.l1.ppqLock = true; x.l1.global = true;
            x.pumpWet = 0.4f; x.defMotion = 0.4f;
        }
        {   // FM BASS had next to nothing above 500 Hz: a growling body and a 3:1 pick
            Patch& x = at("FM BASS");
            x.fm.op[1] = op(1.0f, 3.5f, 0, 0.45f, 0.45f, 0.1f, 14);
            x.fm.op[2] = op(1.0f, 0.6f, 0, 8, 1, 0.12f);
            x.fm.op[3] = op(3.0f, 3.2f, 0, 0.16f, 0.3f, 0.1f, 10);
            x.fm.fbRad = 0.5f;
        }
        {   // SUB DROP sank to 16 Hz at C2, and DRIVE did not reach the sub
            Patch& x = at("SUB DROP");
            x.peFloorHz = 31; x.subDrive = 0.7f; x.subMorphDb = 12;   // (those harmonics covered the layer that MORPH raises)
        }
    }

    void extend() {
        {   // 27. two saw stacks, the second one only at the sides: the modern wide wall
            Patch& x = add("HYPERSAW", "Hypersaw", "LEAD");
            x.poly = 8;
            x.a = saw(7, 0.5f); x.a.mix = 0.6f; x.a.hpRatio = 1.0f; x.a.width = 0.9f;
            x.b = pulse(7, 0.8f, 0.15f, 0.9f); x.b.mix = 0.9f; x.b.hpRatio = 1.0f; x.b.width = 1.0f; x.b.sideOnly = true;
            x.fmode = F_LP24; x.cutoff = 9500; x.res = 0.1f; x.kt = 0.5f; x.envSt = 10; x.touchSt = 22; x.shelfDb = 3;
            x.subSemi = -12; x.subLevel = 0.3f;
            x.amp = env(0.002f, 0.3f, 1, 0.4f); x.mod = env(0.001f, 0.35f, 0.4f, 0.4f);
            lfo(x.l1, L_SMOOTH, 0.5f, D_PITCH, 0.16f, D_CUTOFF, 14);
            mw(x.mw, D_VIB, 22);
            x.morph = MO_BLEND; x.morphMix = 0.8f; x.morphFade = 1; x.morphEven = true; x.morphCutSt = 18;
            x.chorus = 0.15f; x.dlyBeats = 0.75f; x.dlyFb = 0.35f; x.dlyRatio = 0.5f;
            x.revDecay = 3.2f; x.revSize = 1.0f; x.revPre = 0.025f; x.lowCut = 100; x.pumpWet = 0.6f;
            x.defMotion = 0.3f; x.defSpace = 0.5f;
        }
        {   // 28. screaming distorted lead with a kick of pitch at the start
            Patch& x = add("HARD LEAD", "Hard Lead", "LEAD");
            x.vmode = V_LEGATO; x.glide = 0.05f; x.bend = 12;
            x.a = saw(5, 0.4f); x.a.mix = 0.6f; x.a.phaseReset = true; x.a.width = 0.6f; x.a.hpRatio = 0.7f;
            x.b = pulse(1, 0, 0.3f, 0.7f); x.b.phaseReset = true;
            x.pe.from = 12; x.pe.to = 0; x.pe.time = 0.03f; x.pe.exp = true;
            x.fmode = F_LPBP; x.cutoff = 2600; x.res = 0.45f; x.kt = 0.6f; x.envSt = 12; x.touchSt = 20;
            x.amp = env(0.001f, 0.3f, 1, 0.16f); x.mod = env(0.0005f, 0.25f, 0.4f, 0.2f);
            lfo(x.l1, L_SINE, 5.8f, D_PITCH, 0.5f, D_CUTOFF, 12); x.l1.fade = 0.25f;
            mw(x.mw, D_VIB, 40, D_CUTOFF, 10);
            x.morph = MO_PWM;
            x.preShare = 0.5f;
            x.dlyBeats = 0.75f; x.dlyFb = 0.3f; x.dlyRatio = 1.0f; x.revDecay = 2.2f; x.revSize = 0.8f; x.lowCut = 180;
            x.defMotion = 0.3f; x.defDrive = 0.7f; x.defSpace = 0.4f;
        }
        {   // 29. eight-bit arpeggio over three octaves
            Patch& x = add("CHIP ARP", "Chip Arp", "PLUCK");
            x.arp = A_UP; x.arpOct = 3; x.arpBeats = 0.25f; x.arpGateMotion = true; x.mwArpOct = false;
            x.a = pulse(1, 0, 0.25f); x.a.phaseReset = true;
            x.b = wt(T_BASIC, 0.15f, 1, 0, 0.4f, -12); x.b.phaseReset = true;
            x.fmode = F_LP12; x.cutoff = 9000; x.kt = 0.3f; x.touchSt = 24;
            x.mod = env(0.0005f, 0.04f, 0, 0.04f); x.mePwm = 0.2f;
            x.amp = env(0.0005f, 0.35f, 0.25f, 0.05f); x.lenMode = LEN_DR;
            mw(x.mw, D_VIB, 30);
            x.morph = MO_PWM; x.velSens = 0.6f;
            x.chorus = 0; x.dlyBeats = 0.75f; x.dlyFb = 0.45f; x.dlyRatio = 1.2f; x.revDecay = 1.6f; x.revSize = 0.6f; x.lowCut = 90;
            x.defMotion = 0.35f; x.defSpace = 0.35f;
        }
        {   // 30. small, slightly out of tune music box
            Patch& x = add("MUSIC BOX", "Music Box", "KEYS");
            x.a.type = O_FM; x.a.semi = 12;
            x.fm.alg = 3;
            x.fm.op[0] = op(1.0f, 1.0f, 0, 5.0f, 0, 1.2f, 0, 0, 3);
            x.fm.op[1] = op(4.0f, 0.9f, 0, 0.5f, 0, 0.3f, 10, -3);
            x.fm.op[2] = op(3.0f, 0.28f, 0, 1.6f, 0, 0.6f, 0, -3, -4);
            x.fm.op[3] = op(11.0f, 1.3f, 0, 0.07f, 0, 0.05f, 14, -4);
            x.fm.rs = 1; x.fm.morphMask = 0x0A; x.fm.brightMask = 0x0A; x.fm.lfoMask = 0x02;
            x.amp = env(0.0005f, 8.0f, 1, 1.0f); x.lenMode = LEN_DR;
            lfo(x.l1, L_SMOOTH, 1.6f, D_PITCH, 0.35f);
            mw(x.mw, D_FMIDX, 1.0f);
            x.morph = MO_FMIDX; x.velSens = 0.5f;
            x.chorus = 0.15f; x.dlyBeats = 1.0f; x.dlyFb = 0.25f; x.dlyRatio = 0.4f; x.revDecay = 2.8f; x.revSize = 0.7f; x.lowCut = 120;
            x.defMotion = 0.3f; x.defSpace = 0.5f; x.defTouch = 0.3f;
        }
        {   // 31. cold string machine with a glassy octave
            Patch& x = add("ICE STRINGS", "Ice Strings", "PAD");
            x.a = saw(7, 0.52f); x.a.mix = 0.75f; x.a.hpRatio = 1.0f; x.a.width = 1.0f;
            x.b = wt(T_HARM, 0.42f, 3, 0.35f, 0.5f, 12); x.b.width = 1.0f;
            x.fmode = F_LP12; x.cutoff = 5000; x.res = 0.1f; x.kt = 0.4f; x.touchSt = 18;
            x.amp = env(0.35f, 1.0f, 1, 1.4f); x.lenMode = LEN_R;
            lfo(x.l1, L_SINE, 4.8f, D_PITCH, 0.22f, D_AMP, 0.3f); x.l1.fade = 0.7f;
            mw(x.mw, D_CUTOFF, 18);
            x.morph = MO_BLEND; x.morphMix = 0.6f; x.morphFade = 1; x.morphLevelDb = 3.0f; x.velSens = 0.35f;
            x.chorus = 0.5f; x.revDecay = 3.8f; x.revSize = 1.0f; x.revPre = 0.03f; x.lowCut = 140; x.shelfDb = 1.5f;
            x.defMotion = 0.4f; x.defSpace = 0.55f;
        }
        {   // 32. sub plus a gritty saw layer that stays audible under down-tuned guitars
            Patch& x = add("DJENT GRIND", "Djent Grind", "BASS");
            x.vmode = V_MONO; x.bend = 12;
            x.subSemi = 0; x.subLevel = 0.9f;
            x.a = saw(3, 0); x.a.fixedCt = 12; x.a.mix = 0.5f; x.a.hpHz = 180; x.a.phaseReset = true; x.a.width = 0.4f; x.a.level = 0.9f;
            x.b = wt(T_DIGI, 0.6f, 1, 0, 0.9f); x.b.hpHz = 180; x.b.phaseReset = true;
            x.fmode = F_LP24; x.cutoff = 1900; x.res = 0.25f; x.kt = 0.2f; x.envSt = 26; x.touchSt = 24;
            x.mod = env(0.0005f, 0.07f, 0, 0.06f);
            x.amp = env(0.0005f, 0.3f, 1, 0.05f); x.lenMode = LEN_R;
            x.pe.from = 9; x.pe.to = 0; x.pe.time = 0.012f;
            lfo(x.l1, L_SINE, 6.0f, D_CUTOFF, 12);
            mw(x.mw, D_CUTOFF, 20);
            x.morph = MO_BLEND; x.morphFade = 1; x.velSens = 0.4f;
            x.preShare = 0.4f; x.lowCut = 28; x.monoBass = true; x.revDecay = 1.5f; x.revSize = 0.6f;
            x.defMotion = 0.0f; x.defDrive = 0.65f; x.defSpace = 0.0f;
        }
        {   // 33. long gliding sub with a knock
            Patch& x = add("GLIDE 808", "Glide 808", "BASS");
            x.vmode = V_LEGATO; x.glide = 0.12f; x.bend = 12;
            x.subSemi = 0; x.subLevel = 1.0f; x.subDrive = 0.45f;
            x.a = wt(T_BASIC, 0.3f, 1, 0, 0.45f); x.a.hpHz = 90; x.a.phaseReset = true;
            x.pe.from = 14; x.pe.to = 0; x.pe.time = 0.045f; x.pe.exp = true;
            x.fmode = F_LP12; x.cutoff = 900; x.kt = 0.4f; x.envSt = 30; x.touchSt = 24;
            x.mod = env(0.0005f, 0.05f, 0, 0.05f);
            x.amp = env(0.0005f, 4.5f, 0, 0.12f); x.lenMode = LEN_DR;
            lfo(x.l1, L_SINE, 5.0f, D_PITCH, 0.6f);
            mw(x.mw, D_VIB, 40);
            x.morph = MO_ALEVEL; x.velSens = 0.5f;
            x.lowCut = 22; x.monoBass = true; x.revDecay = 1.5f; x.revSize = 0.6f;
            x.defMotion = 0.0f; x.defDrive = 0.4f; x.defSpace = 0.0f; x.defSpread = 0; x.spreadFromZero = true;
        }
        {   // 34. a bass that talks in quarter notes
            Patch& x = add("TALK BASS", "Talk Bass", "BASS");
            x.vmode = V_LEGATO; x.glide = 0.06f;
            x.a = wt(T_VOCAL, 0.35f, 1, 0, 1.0f, 12); x.a.hpHz = 100;
            x.b = saw(3, 0, 0.55f); x.b.fixedCt = 14; x.b.hpHz = 100; x.b.width = 0.4f;
            x.subSemi = 0; x.subLevel = 0.7f;
            x.fmode = F_LP12; x.cutoff = 2800; x.res = 0.35f; x.kt = 0.3f; x.touchSt = 24;
            lfo(x.l1, L_TRI, 1, D_WTPOS, 0.75f, D_CUTOFF, 10); x.l1.beats = 1.0f;
            x.amp = env(0.002f, 0.3f, 1, 0.12f);
            mw(x.mw, D_LFODIV, 1.0f);
            x.morph = MO_WTPOS; x.morphRange = 0.9f; x.velSens = 0.3f;
            x.preShare = 0.4f; x.lowCut = 30; x.monoBass = true; x.revDecay = 1.8f; x.revSize = 0.6f;
            x.defMotion = 0.6f; x.defDrive = 0.45f; x.defSpace = 0.0f;
        }
        {   // 35. the riser upside down: pitch and brightness fall for 4 bars
            Patch& x = add("DOWNLIFTER", "Downlifter", "FX");
            x.riseBars = true;
            x.a = saw(7, 0.7f); x.a.width = 1.0f;
            x.noiseLevel = 0.47f; x.noiseLp = 16000; x.noiseStereo = true;
            x.pe.from = 12; x.pe.to = -12; x.pe.exp = false; x.pe.rise = true;
            x.fmode = F_LP12; x.cutoff = 14000; x.kt = 0; x.envSt = -62; x.res = 0.2f; x.touchSt = 12;
            x.mod = env(4, 0.1f, 1, 3.0f); x.meFall = 0.93f;
            x.amp = env(0.004f, 1.0f, 1, 2.0f); x.lenMode = LEN_R;
            lfo(x.l1, L_SINE, 3.0f, D_PAN, 1.0f); x.l1.rateEnv = -0.85f; x.l1.global = true;
            mw(x.mw, D_PITCH, -12);
            x.pump = P_DUCK4;
            x.morph = MO_NOISE; x.velSens = 0.2f;
            x.dlyBeats = 0.5f; x.dlyFb = 0.35f; x.dlyRatio = 0.35f; x.revDecay = 4.5f; x.revSize = 1.0f; x.lowCut = 50;
            x.defMotion = 0.3f; x.defSpace = 0.6f;
        }
        {   // 36. hit for the first beat of a drop: falling sub, a burst of noise, a long plate
            Patch& x = add("IMPACT", "Impact", "FX");
            x.vmode = V_MONO;
            x.subSemi = -12; x.subLevel = 1.0f; x.subDrive = 0.6f;
            x.a = wt(T_GROWL, 0.4f, 3, 0.5f, 0.35f, -12); x.a.width = 0.9f; x.a.phaseReset = true; x.a.hpHz = 90;
            x.noiseLevel = 0.9f; x.noiseLp = 9000; x.noiseDecay = 0.45f; x.noiseStereo = true;
            x.pe.from = 24; x.pe.to = 0; x.pe.time = 0.13f; x.pe.exp = true; x.peFloorHz = 31;
            x.fmode = F_LP12; x.cutoff = 500; x.res = 0.1f; x.kt = 0; x.envSt = 58; x.touchSt = 20;
            x.mod = env(0.0005f, 0.7f, 0, 0.7f);
            x.amp = env(0.0005f, 2.2f, 0, 1.6f); x.lenMode = LEN_DR;
            lfo(x.l1, L_SMOOTH, 9.0f, D_CUTOFF, 20);
            mw(x.mw, D_CUTOFF, 18);
            x.morph = MO_NOISE; x.velSens = 0.5f;
            x.revDecay = 5.0f; x.revSize = 1.0f; x.revPre = 0.012f; x.lowCut = 24;
            x.defMotion = 0.2f; x.defDrive = 0.4f; x.defSpace = 0.65f;
        }
        {   // 37. bright bell-piano for city-pop intros: the soft tine's body with a 7:1 bell on top
            Patch& x = add("NIGHT BELL", "Night Bell", "CITY POP");
            x.a.type = O_FM;
            x.fm.alg = 3;
            x.fm.op[0] = op(2.0f, 0.5f, 0, 3.2f, 0, 0.9f, 0, 0, 3);
            x.fm.op[1] = op(7.0f, 1.1f, 0, 0.9f, 0, 0.5f, 14, -3);
            x.fm.op[2] = op(1.0f, 1.0f, 0, 7.0f, 0, 0.6f, 0, 0, -3);
            x.fm.op[3] = op(1.0f, 1.5f, 0, 5.0f, 0, 0.5f, 12, -2);
            x.fm.rs = 0.8f; x.fm.maxT = 40; x.fm.morphMask = 0x02; x.fm.brightMask = 0x0A; x.fm.lfoMask = 0x02;
            x.amp = env(0.0005f, 8.0f, 1, 0.8f); x.lenMode = LEN_DR;
            lfo(x.l1, L_SINE, 0.7f, D_PAN, 0.6f, D_PITCH, 0.08f); x.l1.global = true;
            mw(x.mw, D_FMIDX, 1.0f);
            x.morph = MO_FMIDX; x.velSens = 0.6f;
            x.chorus = 0.5f; x.dlyBeats = 0.75f; x.dlyFb = 0.3f; x.dlyRatio = 0.5f; x.revDecay = 2.6f; x.revSize = 0.85f; x.lowCut = 60;
            x.defMotion = 0.4f; x.defSpace = 0.45f; x.defTouch = 0.2f;
        }
    }
};

const FullTable& table() { static const FullTable t; return t; }

} // namespace

int numPatches() { return FullTable::kNum; }
const Patch& patch(int i, bool full) {
    if (i < 0) i = 0;
    if (!full && i < kV11Patches) return classic().p[i];
    return table().p[i < FullTable::kNum ? i : FullTable::kNum - 1];
}

} // namespace prism
