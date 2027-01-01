// crater_lab: renders CRATER sounds on their own, without a host or the engine, and times them. The author's tool:
//   crater_lab <outDir> <note|all> [key=value ...]
//     size dark dirt pump = 0..100   key = 0..11   sub = 0|1   bpm   bpb   bars   soft = 0|1
//     snare = <wav path>             use this snare instead of the SYNTH one
//     beats = <x>                    swells: time from the note to the bar line in beats (default: one bar)
//     reps = <n>                     time n more renders and print the best (warm IR cache)
//     seq = beat:note:vel,...        ONE file instead, played by the real engine (chokes, layers, landing); <note> is
//                                    ignored, len = <beats> is its length. Example: seq=0:84:127,1:84:127 len=4
//     tag = <text>                   added to the file name
// Writes <note>_<name>[_tag].wav (32-bit float, 48 kHz, velocity 127, SPACE 0 dB).
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "crater_core.h"

using namespace crater;

static bool writeF32(const std::string& path, const St& s) {
    std::ofstream f(std::filesystem::u8path(path), std::ios::binary);
    const uint32_t n = (uint32_t)s.size(), bytes = n * 8;
    const auto w32 = [&](uint32_t v) { f.write((const char*)&v, 4); };
    const auto w16 = [&](uint16_t v) { f.write((const char*)&v, 2); };
    f.write("RIFF", 4); w32(36 + bytes); f.write("WAVEfmt ", 8); w32(16); w16(3); w16(2); w32(48000); w32(48000 * 8); w16(8); w16(32); f.write("data", 4); w32(bytes);
    std::vector<float> o((size_t)n * 2);
    for (size_t i = 0; i < n; ++i) { o[2 * i] = s.L[i]; o[2 * i + 1] = s.R[i]; }
    f.write((const char*)o.data(), (std::streamsize)(o.size() * 4));
    return (bool)f;
}

static St playSequence(const Snapshot& s, const std::string& snare, const std::string& seq, double beats) {
    struct N { double b; int note, vel; };
    std::vector<N> ns;
    for (size_t p = 0; p < seq.size();) { N n{}; if (std::sscanf(seq.c_str() + p, "%lf:%d:%d", &n.b, &n.note, &n.vel) == 3) ns.push_back(n); p = seq.find(',', p); if (p == std::string::npos) break; ++p; }
    CraterCore c;
    c.setOffline(true); c.prepare(FS, 480);
    c.setParam(P_SIZE, (float)s.size / 100); c.setParam(P_DARK, (float)s.dark / 100); c.setParam(P_DIRT, (float)s.dirt / 100); c.setParam(P_PUMP, (float)s.pump / 100);
    c.setParam(P_KEY, (float)s.key / 11); c.setParam(P_SUB, (float)s.sub); c.setParam(P_LENGTH, (float)std::lround(std::log2((double)s.bars)) / 3);
    if (!snare.empty()) c.dropSnare(snare.c_str());
    c.prepare(FS, 480);
    const double bpm = s.milliBpm / 1000.0, spb = 60 / bpm * FS;
    St o((size_t)std::llround(beats * spb));
    for (size_t p = 0; p < o.size(); p += 480) {
        const int m = (int)std::min<size_t>(480, o.size() - p);
        std::vector<MidiEvent> ev;
        for (const N& n : ns) { const long long at = std::llround(n.b * spb) - (long long)p; if (at >= 0 && at < m) { MidiEvent e{}; e.offset = (int)at; e.status = 0x90; e.data1 = (uint8_t)n.note; e.data2 = (uint8_t)n.vel; ev.push_back(e); } }
        Transport t; t.valid = t.playing = true; t.bpm = bpm; t.ppq = (double)p / spb;
        c.setTransport(t); c.setMidi(ev.data(), (int)ev.size());
        float* out[2] = {o.L.data() + p, o.R.data() + p};
        c.process(nullptr, out, m);
    }
    return o;
}

int main(int argc, char** argv) {
    if (argc < 3) { std::printf("usage: crater_lab <outDir> <note|all> [key=value ...]   (see the top of tests/crater_lab.cpp)\n"); return 1; }
    const std::string dir = argv[1], what = argv[2];
    Snapshot s;
    std::string snarePath, tag, seq;
    double beats = 0, len = 16; bool soft = false; int reps = 0;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i]; const size_t e = a.find('=');
        if (e == std::string::npos) { std::printf("bad argument: %s\n", a.c_str()); return 1; }
        const std::string k = a.substr(0, e), v = a.substr(e + 1); const double x = std::atof(v.c_str());
        if (k == "size") s.size = (int)x; else if (k == "dark") s.dark = (int)x; else if (k == "dirt") s.dirt = (int)x; else if (k == "pump") s.pump = (int)x;
        else if (k == "key") s.key = (int)x; else if (k == "sub") s.sub = (int)x; else if (k == "bpm") s.milliBpm = (int)std::lround(x * 1000); else if (k == "bpb") s.milliBpb = (int)std::lround(x * 1000);
        else if (k == "bars") s.bars = (int)x; else if (k == "soft") soft = x != 0; else if (k == "snare") snarePath = v; else if (k == "beats") beats = x; else if (k == "reps") reps = (int)x; else if (k == "tag") tag = v; else if (k == "seq") seq = v; else if (k == "len") len = x;
        else { std::printf("unknown key: %s\n", k.c_str()); return 1; }
    }
    std::shared_ptr<const SnareFile> sn;
    if (!snarePath.empty()) { sn = loadSnareFile(snarePath); if (!sn) { std::printf("can't read the snare file\n"); return 1; } s.snare = sn->hash; }
    std::filesystem::create_directories(std::filesystem::u8path(dir));
    if (!seq.empty()) {
        const St o = playSequence(s, snarePath, seq, len);
        const std::string file = dir + "/seq" + (tag.empty() ? "" : "_" + tag) + ".wav";
        std::printf("%s: %.2f s, peak %.2f dBTP\n", file.c_str(), o.size() / FS, todb(truePeak(o)));
        return writeF32(file, o) ? 0 : 1;
    }
    double total = 0;
    for (int i = 0; i < numSounds(); ++i) {
        const SoundDef& d = sound(i);
        if (what != "all" && std::atoi(what.c_str()) != d.note) continue;
        const RenderKey k = makeKey(i, soft, s);
        auto r = renderSound(k, sn.get());
        const double cold = r->renderMs;
        double warm = 1e9;
        for (int q = 0; q < reps; ++q) warm = std::min(warm, renderSound(k, sn.get())->renderMs);
        total += cold;
        St o = r->dry.toSt();
        if (d.kind == K_SWELL) o = playSwell(*r, d, (beats > 0 ? beats : s.milliBpb / 1000.0) * 60000.0 / s.milliBpm);
        else addTo(o, r->wet.toSt());
        std::string name = d.name;
        for (char& c : name) if (c == ' ') c = '_';
        const std::string file = dir + "/" + std::to_string(d.note) + "_" + name + (tag.empty() ? "" : "_" + tag) + ".wav";
        if (!writeF32(file, o)) std::printf("write failed: %s\n", file.c_str());
        std::printf("%-3d %-16s %6.2f s  first render %6.1f ms", d.note, d.name, o.size() / FS, cold);
        if (reps) std::printf("  best %6.1f ms", warm);
        std::printf("  gain %+6.2f dB  %5.2f MB  peak %.2f dBTP\n", r->gainDb, r->bytes() / 1048576.0, todb(truePeak(o)));
    }
    std::printf("total %.0f ms (one thread)\n", total);
    return 0;
}
