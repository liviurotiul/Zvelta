#include "testkit.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <string>
#include "gui/pixel_gui.h"
#include "dsp/fft.h"

namespace tk {

double toneDb(const std::vector<float>& x, size_t start, double f, double fs) {
    const double w = 2.0 * 3.14159265358979 * f / fs, c = 2.0 * std::cos(w);
    double s1 = 0, s2 = 0;
    const size_t n = x.size() - start;
    for (size_t i = start; i < x.size(); ++i) { const double s = x[i] + c * s1 - s2; s2 = s1; s1 = s; }
    const double p = s1 * s1 + s2 * s2 - c * s1 * s2;
    return 20.0 * std::log10(std::sqrt(std::fmax(p, 0.0)) / (n / 2.0) + 1e-12);
}

double rmsDb(const std::vector<float>& x, size_t start, size_t end) {
    if (end > x.size()) end = x.size();
    double s = 0;
    for (size_t i = start; i < end; ++i) s += (double)x[i] * x[i];
    return 10.0 * std::log10(s / (double)(end > start ? end - start : 1) + 1e-20);
}

bool allFinite(const std::vector<float>& x) {
    for (float v : x) if (!std::isfinite(v)) return false;
    return true;
}

std::vector<float> run(PluginCore* core, const std::vector<float>& in, int block, std::vector<float>* right) {
    std::vector<float> outL(in.size()), outR(in.size());
    std::vector<float> l(block), r(block);
    for (size_t p = 0; p < in.size(); p += block) {
        const int n = (int)std::min<size_t>(block, in.size() - p);
        std::memcpy(l.data(), in.data() + p, n * sizeof(float));
        std::memcpy(r.data(), in.data() + p, n * sizeof(float));
        const float* ins[2] = {l.data(), r.data()};
        float* outs[2] = {l.data(), r.data()}; // in-place, like most hosts
        core->process(ins, outs, n);
        std::memcpy(outL.data() + p, l.data(), n * sizeof(float));
        std::memcpy(outR.data() + p, r.data(), n * sizeof(float));
    }
    if (right) *right = outR;
    return outL;
}

double benchPercent(PluginCore* core, double fs, double seconds, int block) {
    std::vector<float> l(block), r(block);
    double ph = 0;
    const int blocks = (int)(fs * seconds / block);
    BenchLock lock;
    CpuTimer t;
    for (int b = 0; b < blocks; ++b) {
        for (int i = 0; i < block; ++i) {
            ph += 2 * 3.14159265 * 73.4 / fs;
            l[i] = r[i] = (float)(0.3 * std::sin(ph) + 0.15 * std::sin(1.5 * ph) + 0.05 * std::sin(7 * ph));
        }
        const float* ins[2] = {l.data(), r.data()};
        float* outs[2] = {l.data(), r.data()};
        core->process(ins, outs, block);
    }
    return t.seconds() / seconds * 100.0;
}

double bench(PluginCore* core, double fs, const std::vector<int>& notes, int block, int runs, double seconds) {
    const int blocks = std::max(1, (int)(fs * seconds / block));
    // 1 s of a two-note tone with a decaying strum on top, looped (whole periods: no click at the seam)
    const int period = std::max(1, (int)fs / block) * block;
    std::vector<float> sig((size_t)period, 0.f), l((size_t)block), r((size_t)block);
    const bool synth = pluginDescriptor().isInstrument;
    if (!synth) {
        const double w = 2 * 3.14159265358979 / period;
        for (int i = 0; i < period; ++i) {
            const double strum = std::exp(-6.0 * std::fmod(4.0 * i / period, 1.0));
            sig[(size_t)i] = (float)((0.15 + 0.25 * strum) * (std::sin(w * 73 * i) + 0.5 * std::sin(w * 110 * i) + 0.2 * std::sin(w * 511 * i)));
        }
    }
    size_t pos = 0;
    auto go = [&](int n) {
        for (int b = 0; b < n; ++b) {
            std::memcpy(l.data(), sig.data() + pos, (size_t)block * sizeof(float));
            std::memcpy(r.data(), sig.data() + pos, (size_t)block * sizeof(float));
            pos = (pos + (size_t)block) % (size_t)period;
            const float* ins[2] = {l.data(), r.data()};
            float* outs[2] = {l.data(), r.data()};
            core->process(ins, outs, block);
        }
    };
    if (synth && !notes.empty()) {
        std::vector<MidiEvent> on;
        for (int n : notes) on.push_back(noteOn(0, n, 100));
        core->setMidi(on.data(), (int)on.size());
        go(1);
        core->setMidi(nullptr, 0);
    }
    BenchLock lock;
    go(std::max(1, (int)(0.3 * fs / block)));   // attacks, caches
    double best = 1e9;
    for (int k = 0; k < runs; ++k) {
        CpuTimer t;
        go(blocks);
        best = std::min(best, t.seconds());
    }
    return best / ((double)blocks * block / fs) * 100.0;
}

int knobsWithoutHelp(PluginCore* core) {
    int missing = 0;
    for (int i = 0; i < core->numParams(); ++i) {
        const char* h = core->info(i).help;
        if (!h || !h[0]) ++missing;
    }
    return missing;
}

int checkKnobLayout(PluginCore* core) {
    gui::Editor* e = core->createEditor();
    if (!e) { std::printf("  layout: no editor\n"); return 1; }
    int bad = 0;
    const auto& ks = e->knobs();
    auto overlap = [](const gui::Rect& a, const gui::Rect& b) { return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1; };
    auto inside = [](const gui::Rect& a, const gui::Rect& o) { return a.x0 >= o.x0 && a.x1 <= o.x1 && a.y0 >= o.y0 && a.y1 <= o.y1; };
    for (size_t i = 0; i < ks.size(); ++i) {
        const gui::Rect h = e->knobHitBox(i), f = e->knobFootprint(i);
        if (ks[i].param < 0 || ks[i].param >= core->numParams()) { std::printf("  layout: knob %d has bad param %d\n", (int)i, ks[i].param); ++bad; continue; }
        if (!inside(h, gui::layout::kKnobArea) || !inside(f, gui::layout::kKnobArea)) {
            std::printf("  layout: knob for param %d (%d,%d) leaves the knob area\n", ks[i].param, ks[i].cx, ks[i].cy); ++bad;
        }
        for (size_t j = i + 1; j < ks.size(); ++j) {
            if (overlap(h, e->knobHitBox(j))) { std::printf("  layout: hit boxes of params %d and %d overlap\n", ks[i].param, ks[j].param); ++bad; }
            if (overlap(f, e->knobFootprint(j))) { std::printf("  layout: footprints of params %d and %d overlap\n", ks[i].param, ks[j].param); ++bad; }
        }
        const gui::KnobGeom& g = gui::knobGeom(ks[i].size);
        const int p = ks[i].param;
        if (ks[i].size == gui::KnobSize::Button && core->info(p).stepCount != 1) {
            std::printf("  layout: button for param %d but its stepCount is %d (must be 1)\n", p, core->info(p).stepCount); ++bad;
        }
        if ((int)std::strlen(core->info(p).name) > g.maxLabel) {
            std::printf("  layout: label '%s' is longer than %d chars\n", core->info(p).name, g.maxLabel); ++bad;
        }
        const float keep = core->param(p);
        for (int k = 0; k <= 40; ++k) {
            core->setParam(p, k / 40.f);
            char buf[64], tight[64];
            core->displayText(p, buf, sizeof buf);
            char* d = tight;
            for (const char* c = buf; *c; ++c) if (*c != ' ') *d++ = *c;
            *d = 0;
            if (gui::Canvas::textW(tight) > g.lcdW - 4) {
                std::printf("  layout: value '%s' of param %d does not fit its LCD\n", buf, p); ++bad; break;
            }
        }
        core->setParam(p, keep);
    }
    const int n = std::min(10, core->numParams());
    for (int p = 0; p < n; ++p) {
        int cnt = 0;
        for (const auto& k : ks) cnt += k.param == p;
        if (cnt != 1) { std::printf("  layout: param %d has %d knobs\n", p, cnt); ++bad; }
    }
    delete e;
    return bad;
}

bool screenshot(PluginCore* core, const char* path, int hoverX, int hoverY, bool tooltip) {
    gui::Editor* e = core->createEditor();
    if (!e) return false;
    if (hoverX >= 0) e->simulateHover(hoverX, hoverY, tooltip);
    const std::vector<uint32_t>& px = e->renderFrame();
    const std::string p(path);
    const bool png = p.size() > 4 && (p.compare(p.size() - 4, 4, ".png") == 0 || p.compare(p.size() - 4, 4, ".PNG") == 0);
    const bool ok = png ? writePng(path, px.data(), e->width(), e->height()) : writeBmp(path, px.data(), e->width(), e->height());
    delete e;
    return ok;
}

void makeParentDirs(const char* path) {
    std::error_code ec;   // (a real problem shows up as the failing fopen)
    const std::filesystem::path dir = std::filesystem::path(path).parent_path();
    if (!dir.empty()) std::filesystem::create_directories(dir, ec);
}

bool writeBmp(const char* path, const uint32_t* px, int w, int h) {
    makeParentDirs(path);
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const int stride = (w * 3 + 3) & ~3;
    const uint32_t dataSize = (uint32_t)(stride * h);
    uint8_t fh[14] = {'B', 'M'};
    uint8_t ih[40] = {};
    auto put32 = [](uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); };
    put32(fh + 2, 54 + dataSize);
    put32(fh + 10, 54);
    put32(ih, 40);
    put32(ih + 4, (uint32_t)w);
    put32(ih + 8, (uint32_t)h);
    ih[12] = 1; ih[14] = 24;
    put32(ih + 20, dataSize);
    std::fwrite(fh, 1, 14, f);
    std::fwrite(ih, 1, 40, f);
    std::vector<uint8_t> row((size_t)stride);
    for (int y = h - 1; y >= 0; --y) {
        for (int x = 0; x < w; ++x) {
            const uint32_t v = px[(size_t)y * w + x];
            row[x * 3] = (uint8_t)v; row[x * 3 + 1] = (uint8_t)(v >> 8); row[x * 3 + 2] = (uint8_t)(v >> 16);
        }
        std::fwrite(row.data(), 1, (size_t)stride, f);
    }
    return std::fclose(f) == 0;
}

// PNG with a small built-in deflate (one block, fixed Huffman codes, greedy LZ77): pixel art packs well
bool writePng(const char* path, const uint32_t* px, int w, int h) {
    if (w < 1 || h < 1) return false;
    static uint32_t crcTab[256];
    if (!crcTab[1])
        for (uint32_t n = 0; n < 256; ++n) { uint32_t c = n; for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; crcTab[n] = c; }

    std::vector<uint8_t> raw;
    raw.reserve((size_t)h * ((size_t)w * 3 + 1));
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);   // filter: none
        for (int x = 0; x < w; ++x) { const uint32_t v = px[(size_t)y * w + x]; raw.push_back((uint8_t)(v >> 16)); raw.push_back((uint8_t)(v >> 8)); raw.push_back((uint8_t)v); }
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    uint32_t bits = 0; int nb = 0;
    auto put = [&](uint32_t v, int n) { bits |= v << nb; nb += n; while (nb >= 8) { z.push_back((uint8_t)bits); bits >>= 8; nb -= 8; } };
    auto code = [&](uint32_t c, int n) { uint32_t r = 0; for (int i = 0; i < n; ++i) r |= ((c >> i) & 1u) << (n - 1 - i); put(r, n); };   // Huffman codes go MSB first
    auto lit = [&](int s) {
        if (s < 144) code(0x30u + (uint32_t)s, 8); else if (s < 256) code(0x190u + (uint32_t)(s - 144), 9);
        else if (s < 280) code((uint32_t)(s - 256), 7); else code(0xC0u + (uint32_t)(s - 280), 8);
    };
    static const int lenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const int lenBits[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const int dstBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const int dstBits[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    put(1, 1); put(1, 2);
    const size_t n = raw.size();
    std::vector<int> head(1 << 15, -1), prev(n, -1);
    auto hash = [&](size_t i) { return ((raw[i] * 2654435761u) ^ (raw[i + 1] * 40503u << 7) ^ (raw[i + 2] * 97u << 3)) >> 5 & 0x7FFF; };
    for (size_t i = 0; i < n;) {
        int best = 0; size_t dist = 0;
        if (i + 3 < n) {
            const size_t lim = std::min<size_t>(258, n - i);
            int tries = 24;
            for (int j = head[hash(i)]; j >= 0 && i - (size_t)j <= 32768 && tries-- > 0; j = prev[(size_t)j]) {
                size_t k = 0;
                while (k < lim && raw[(size_t)j + k] == raw[i + k]) ++k;
                if ((int)k > best) { best = (int)k; dist = i - (size_t)j; if (k == lim) break; }
            }
        }
        const size_t step = best >= 3 ? (size_t)best : 1;
        if (best >= 3) {
            int a = 28; while (lenBase[a] > best) --a;
            lit(257 + a); put((uint32_t)(best - lenBase[a]), lenBits[a]);
            int d = 29; while (dstBase[d] > (int)dist) --d;
            code((uint32_t)d, 5); put((uint32_t)((int)dist - dstBase[d]), dstBits[d]);
        } else lit(raw[i]);
        for (size_t k = 0; k < step; ++k, ++i)
            if (i + 3 < n) { const uint32_t q = hash(i); prev[i] = head[q]; head[q] = (int)i; }
    }
    lit(256);
    if (nb) put(0, 8 - nb);
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) { a = (a + v) % 65521; b = (b + a) % 65521; }
    const uint32_t adler = b << 16 | a;
    for (int k = 24; k >= 0; k -= 8) z.push_back((uint8_t)(adler >> k));

    makeParentDirs(path);
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    std::fwrite(sig, 1, 8, f);
    auto chunk = [&](const char* type, const std::vector<uint8_t>& d) {
        auto be = [](uint8_t* p, uint32_t v) { for (int k = 0; k < 4; ++k) p[k] = (uint8_t)(v >> (24 - 8 * k)); };
        uint8_t hd[8], tl[4];
        be(hd, (uint32_t)d.size());
        std::memcpy(hd + 4, type, 4);
        uint32_t c = 0xFFFFFFFFu;
        for (int k = 4; k < 8; ++k) c = crcTab[(c ^ hd[k]) & 255] ^ (c >> 8);
        for (uint8_t v : d) c = crcTab[(c ^ v) & 255] ^ (c >> 8);
        be(tl, c ^ 0xFFFFFFFFu);
        std::fwrite(hd, 1, 8, f);
        if (!d.empty()) std::fwrite(d.data(), 1, d.size(), f);
        std::fwrite(tl, 1, 4, f);
    };
    std::vector<uint8_t> hdr(13, 0);
    for (int k = 0; k < 4; ++k) { hdr[(size_t)k] = (uint8_t)((uint32_t)w >> (24 - 8 * k)); hdr[(size_t)k + 4] = (uint8_t)((uint32_t)h >> (24 - 8 * k)); }
    hdr[8] = 8; hdr[9] = 2;   // 8 bit RGB
    chunk("IHDR", hdr);
    chunk("IDAT", z);
    chunk("IEND", {});
    return std::fclose(f) == 0;
}

MidiEvent pitchBend(int offset, float bend, int ch) {
    int b = (int)std::lround(bend * 8192.0f) + 8192;
    b = std::min(16383, std::max(0, b));
    return MidiEvent{offset, (uint8_t)(0xE0 | ch), (uint8_t)(b & 0x7F), (uint8_t)(b >> 7), 0};
}

std::vector<float> runSynth(PluginCore* core, std::vector<MidiEvent> events, size_t numSamples, int block,
                            std::vector<float>* right, double bpm, double fs) {
    std::stable_sort(events.begin(), events.end(), [](const MidiEvent& a, const MidiEvent& b) { return a.offset < b.offset; });
    std::vector<float> outL(numSamples), outR(numSamples);
    std::vector<float> zero(block, 0.f), l(block), r(block);
    std::vector<MidiEvent> chunk;
    chunk.reserve(events.size() + 1);
    size_t e = 0;
    for (size_t p = 0; p < numSamples; p += block) {
        const int n = (int)std::min<size_t>(block, numSamples - p);
        chunk.clear();
        while (e < events.size() && (size_t)events[e].offset < p + n) {
            MidiEvent m = events[e++];
            m.offset = (int32_t)((size_t)m.offset < p ? 0 : (size_t)m.offset - p);
            chunk.push_back(m);
        }
        Transport t;
        if (bpm > 0) { t.bpm = bpm; t.valid = true; t.playing = true; t.ppq = (double)p / fs * bpm / 60.0; }
        core->setTransport(t);
        core->setMidi(chunk.data(), (int)chunk.size());
        const float* ins[2] = {zero.data(), zero.data()};
        float* outs[2] = {l.data(), r.data()};
        core->process(ins, outs, n);
        core->setMidi(nullptr, 0);
        std::memcpy(outL.data() + p, l.data(), n * sizeof(float));
        std::memcpy(outR.data() + p, r.data(), n * sizeof(float));
    }
    if (right) *right = outR;
    return outL;
}

double benchSynth(PluginCore* core, double fs, double seconds, const std::vector<int>& notes, int block) {
    std::vector<float> zero(block, 0.f), l(block), r(block);
    std::vector<MidiEvent> on;
    for (int nn : notes) on.push_back(noteOn(0, nn, 100));
    const int blocks = (int)(fs * seconds / block);
    const float* ins[2] = {zero.data(), zero.data()};
    float* outs[2] = {l.data(), r.data()};
    BenchLock lock;
    Transport stopped;       // not the frozen "playing" position the run before this one left
    stopped.valid = true;
    core->setTransport(stopped);
    // start the notes and let attacks settle (not timed)
    core->setMidi(on.data(), (int)on.size());
    core->process(ins, outs, block);
    core->setMidi(nullptr, 0);
    for (int b = 0; b < (int)(0.5 * fs / block); ++b) core->process(ins, outs, block);
    CpuTimer t;
    for (int b = 0; b < blocks; ++b) core->process(ins, outs, block);
    return t.seconds() / seconds * 100.0;
}

double peakFreq(const std::vector<float>& x, size_t start, size_t len, double fs, double fmin, double fmax) {
    if (start >= x.size() || len < 8) return 0;
    len = std::min(len, x.size() - start);
    int n = 1;
    while ((size_t)n < len * 4) n <<= 1;
    dsp::FFT fft;
    fft.init(n);
    std::vector<dsp::Cf> buf(n, dsp::Cf{0.f, 0.f});
    for (size_t i = 0; i < len; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979 * (double)i / (double)(len - 1));
        buf[i].r = (float)(x[start + i] * w);
    }
    fft.forward(buf.data());
    std::vector<double> mag(n / 2);
    for (int k = 0; k < n / 2; ++k) mag[k] = std::sqrt((double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i) + 1e-30;
    const int k0 = std::max(1, (int)(fmin / fs * n)), k1 = std::min(n / 2 - 2, (int)(fmax / fs * n) + 1);
    int best = k0;
    for (int k = k0; k <= k1; ++k) if (mag[k] > mag[best]) best = k;
    const double a = std::log(mag[best - 1]), b = std::log(mag[best]), c = std::log(mag[best + 1]);
    const double d = 0.5 * (a - c) / (a - 2 * b + c);
    return (best + (std::isfinite(d) ? d : 0.0)) * fs / n;
}

double pitchAutocorr(const std::vector<float>& x, size_t start, size_t len, double fs, double fmin, double fmax) {
    if (start >= x.size()) return 0;
    len = std::min(len, x.size() - start);
    const int lagMin = std::max(2, (int)(fs / fmax));
    const int lagMax = std::min((int)(len / 2), (int)(fs / fmin) + 1);
    const int W = (int)len - lagMax - 2;
    if (W < 16 || lagMax <= lagMin) return 0;
    const float* s = x.data() + start;
    std::vector<double> d(lagMax + 2, 0.0), cm(lagMax + 2, 1.0);
    for (int lag = 1; lag <= lagMax + 1; ++lag) {
        double acc = 0;
        for (int i = 0; i < W; ++i) { const double v = (double)s[i] - s[i + lag]; acc += v * v; }
        d[lag] = acc;
    }
    double run = 0;
    for (int lag = 1; lag <= lagMax + 1; ++lag) { run += d[lag]; cm[lag] = run > 0 ? d[lag] * lag / run : 1.0; }
    int best = -1;
    for (int lag = lagMin; lag <= lagMax; ++lag)
        if (cm[lag] < 0.15 && cm[lag] <= cm[lag - 1] && cm[lag] <= cm[lag + 1]) { best = lag; break; }
    if (best < 0) {
        best = lagMin;
        for (int lag = lagMin; lag <= lagMax; ++lag) if (cm[lag] < cm[best]) best = lag;
    }
    const double a = cm[best - 1], b = cm[best], c = cm[best + 1];
    const double den = a - 2 * b + c;
    const double off = den != 0 ? 0.5 * (a - c) / den : 0.0;
    return fs / (best + off);
}

double maxStep(const std::vector<float>& x, size_t start, size_t end) {
    end = std::min(end, x.size());
    double m = 0;
    for (size_t i = start + 1; i < end; ++i) m = std::max(m, (double)std::fabs(x[i] - x[i - 1]));
    return m;
}

double peakAbs(const std::vector<float>& x, size_t start, size_t end) {
    end = std::min(end, x.size());
    double m = 0;
    for (size_t i = start; i < end; ++i) m = std::max(m, (double)std::fabs(x[i]));
    return m;
}

bool writeWav(const char* path, const std::vector<float>& L, const std::vector<float>& R, double fs) {
    makeParentDirs(path);
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const uint32_t n = (uint32_t)std::min(L.size(), R.size());
    const uint32_t dataSize = n * 6, rate = (uint32_t)fs;
    auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); w32(36 + dataSize); std::fwrite("WAVEfmt ", 1, 8, f);
    w32(16); w16(1); w16(2); w32(rate); w32(rate * 6); w16(6); w16(24);
    std::fwrite("data", 1, 4, f); w32(dataSize);
    std::vector<uint8_t> buf((size_t)n * 6);
    for (uint32_t i = 0; i < n; ++i) {
        const float ch[2] = {L[i], R[i]};
        for (int c = 0; c < 2; ++c) {
            double v = ch[c];
            if (!(v == v)) v = 0;
            v = std::max(-1.0, std::min(1.0, v));
            const int32_t q = (int32_t)std::lround(v * 8388607.0);
            uint8_t* o = &buf[(size_t)i * 6 + c * 3];
            o[0] = (uint8_t)q; o[1] = (uint8_t)(q >> 8); o[2] = (uint8_t)(q >> 16);
        }
    }
    std::fwrite(buf.data(), 1, buf.size(), f);
    std::fclose(f);
    return true;
}

} // namespace tk
