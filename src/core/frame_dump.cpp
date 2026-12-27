#include <cmath>
// wst_frame_dump <rom> <frames> <out.png> [ramKB] : run N frames headless, dump framebuffer.
#include "st_machine.h"
#include "png_writer.h"
#include "host_floppy.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <cstdlib>
#include <string>
#include <filesystem>
#include <vector>

static unsigned g_wideFrames = 0, g_maxW = 0, g_maxH = 0;
int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: wst_frame_dump rom frames out.png [ramKB]\n"); return 2; }
    wst::StMachine m;
    if (!m.loadRom(argv[1])) { std::fprintf(stderr, "bad rom\n"); return 1; }
    if (argc > 4) m.setRamSize(std::strtoull(argv[4], nullptr, 10) * 1024);
    m.reset();
    if (const char* dsk = std::getenv("WST_DISK")) { if (!m.fdc().loadDisk(0, dsk)) { std::fprintf(stderr, "bad disk\n"); return 1; } }
    for (unsigned n = 0; n < 8; n++) { char nm[16]; std::snprintf(nm, sizeof nm, "WST_ACSI%u", n); if (const char* v = std::getenv(nm)) if (!m.fdc().acsi().attach(n, v, true)) { std::fprintf(stderr, "bad acsi image %s\n", v); return 1; } }
    for (unsigned n = 0; n < 2; n++) { const char* v = std::getenv(n ? "WST_IDE1" : "WST_IDE0"); if (v && !m.ide().attach(n, v, true)) { std::fprintf(stderr, "bad ide image %s\n", v); return 1; } }   // read-only: test runs never touch the image
    if (const char* dir = std::getenv("WST_HOSTDIR")) {
        wst::HostFloppyOptions o; std::string err; std::vector<std::uint8_t> img;
        if (const char* ar = std::getenv("WST_AUTORUN")) o.autorun = std::filesystem::path(dir) / ar;
        o.autoFolder = std::getenv("WST_AUTOFOLDER") != nullptr;
        if (!wst::buildHostFloppy(dir, o, img, err)) { std::fprintf(stderr, "floppy: %s\n", err.c_str()); return 1; }
        if (const char* sv = std::getenv("WST_SAVEIMG")) { std::FILE* f = std::fopen(sv, "wb"); std::fwrite(img.data(), 1, img.size(), f); std::fclose(f); }
        m.fdc().insertDisk(0, std::move(img));
    }
    const std::uint64_t frames = std::strtoull(argv[2], nullptr, 10);
    unsigned kf = 0, kc = 0; if (const char* k = std::getenv("WST_KEY")) { kc = unsigned(std::strtoul(k, nullptr, 16)); kf = 1000; }
    unsigned jp = 1, jf = 0; if (const char* j = std::getenv("WST_JOY")) { jp = unsigned(std::atoi(j)); jf = std::getenv("WST_JOYF") ? unsigned(std::atoi(std::getenv("WST_JOYF"))) : 1000; }   // WST_JOY=<port>: fire held from frame 1000
    if (const char* ta = std::getenv("WST_TRACEAT")) {   // run single steps until the PC reaches this address (hex); print the last 64 PCs
        const std::uint32_t target = std::uint32_t(std::strtoul(ta, nullptr, 16)); std::uint32_t ring[2048] = {}; unsigned ri = 0;
        while (m.vblCount() < frames) { const std::uint32_t pc = m.getPC() & 0xFFFFFF; ring[ri++ & 2047] = pc; if (pc == target) { std::printf("TRACEAT %06X reached at frame %llu; last PCs:", target, (unsigned long long)m.vblCount()); for (unsigned i = 0; i < 2048; ++i) std::printf(" %06X", ring[(ri + i) & 2047]); std::printf("\n"); for (unsigned i = 2000; i < 2048; ++i) { int len = 0; std::string s = m.disassemble("%p: %i", ring[(ri + i) & 2047], &len); std::printf("%s\n", s.c_str()); } break; } m.executeInstructions(1); }
    }
    if (const char* pp = std::getenv("WST_PCPROBE")) {   // WST_PCPROBE=<hexpc>:<dreg>: each time the PC reaches it print vbl, line, line cycle and the data register (compare with Hatari's debugger)
        const std::uint32_t target = std::uint32_t(std::strtoul(pp, nullptr, 16)); const char* c = std::strchr(pp, ':'); const int dr = c ? std::atoi(c + 1) : 0; unsigned n = 0;
        while (m.vblCount() < frames) { if ((m.getPC() & 0xFFFFFF) == target && n++ < 4000) { std::printf("PROBE vbl=%llu line=%u cyc=%llu D%d=%X A0=%X [", (unsigned long long)m.vblCount(), m.glueLine(), (unsigned long long)m.glueAccumulator(), dr, (unsigned)m.getD(dr), (unsigned)m.getA(0)); for (unsigned i = 0; i < 16; ++i) std::printf("%02x", m.read8(m.getA(0) + i)); std::printf("]\n"); } m.executeInstructions(1); }
    }
    if (const char* ia = std::getenv("WST_ITERAT")) {   // run until the PC reaches this address, then print 70 instructions with their cycle cost
        const std::uint32_t target = std::uint32_t(std::strtoul(ia, nullptr, 16)); bool hit = false;
        while (m.vblCount() < frames) { if ((m.getPC() & 0xFFFFFF) == target && m.vblCount() > frames / 2) { hit = true; break; } m.executeInstructions(1); }
        if (hit) { std::uint64_t t0 = m.totalCycles(), sum = 0; for (int i = 0; i < 70; ++i) { const std::uint32_t pc = m.getPC() & 0xFFFFFF; int len = 0; std::string s = m.disassemble("%p: %i", pc, &len); const std::uint64_t b = m.totalCycles(); m.executeInstructions(1); const std::uint64_t d = m.totalCycles() - b; sum += d; std::printf("IT %-48s %llu (sum %llu)\n", s.c_str(), (unsigned long long)d, (unsigned long long)sum); } (void)t0; }
    }
    if (const char* sp = std::getenv("WST_BREAKROM")) {   // run (single steps) from frame N until the PC enters the ROM start $E00000-$E00200; print the last PCs
        const std::uint64_t from = std::strtoull(sp, nullptr, 10); std::uint32_t ring[2048] = {}; unsigned ri = 0;
        while (m.vblCount() < frames) { const std::uint32_t pc = m.getPC() & 0xFFFFFF; ring[ri++ & 2047] = pc; if (m.vblCount() >= from && pc >= 0xE00000 && pc < 0xE00200 && pc != 0xE00074 && pc != 0xE000B2) { std::printf("ROM entry at frame %llu; last PCs:", (unsigned long long)m.vblCount()); for (unsigned i = 0; i < 64; ++i) std::printf(" %06X", ring[(ri + i) & 63]); std::printf("\n"); break; } m.executeInstructions(1); }
    }
    unsigned dmaFrames = 0; std::uint64_t lastVbl = 0; std::map<std::uint32_t, unsigned> pcHist; const bool wantHist = std::getenv("WST_PCHIST") != nullptr; const std::uint64_t histFrom = wantHist ? std::strtoull(std::getenv("WST_PCHIST"), nullptr, 10) : 0;
    while (m.vblCount() < frames) { if (m.vblCount() != lastVbl) { lastVbl = m.vblCount(); if (std::getenv("WST_BLITSEQ")) std::fprintf(stderr, "BF\n");
 if (std::getenv("WST_PALTRACE")) { static std::uint16_t last[16] = {}; bool ch = false; for (int i = 0; i < 16; ++i) { std::uint16_t v = m.read16(0xFF8240 + 2 * i); if (v != last[i]) { ch = true; last[i] = v; } } if (ch) { std::printf("PT %llu:", (unsigned long long)lastVbl); for (int i = 0; i < 16; ++i) std::printf(" %03X", last[i]); std::printf("\n"); } } if (std::getenv("WST_RED") && lastVbl >= (std::getenv("WST_RED_FROM") ? std::strtoull(std::getenv("WST_RED_FROM"), nullptr, 10) : 2990ull) && lastVbl < (std::getenv("WST_RED_FROM") ? std::strtoull(std::getenv("WST_RED_FROM"), nullptr, 10) + 600 : 3050ull)) { const auto& f0 = m.framebuffer(); unsigned red = 0; for (unsigned y = 150; y < 200; ++y) for (unsigned x = 120; x < 200; ++x) { const std::uint32_t p = f0.pixels[y * wst::Framebuffer::kMaxWidth + x]; if (((p >> 16) & 255) > 150 && ((p >> 8) & 255) < 90 && (p & 255) < 90) ++red; } std::printf("f%llu red=%u fn=%llu\n", (unsigned long long)lastVbl, red, (unsigned long long)f0.frameNumber); } if (m.steAudio().playing()) ++dmaFrames; { const auto& fw = m.framebuffer(); static std::uint64_t lastN = ~0ull; if (fw.frameNumber != lastN) { lastN = fw.frameNumber; if (fw.width != 320 && fw.width != 640) ++g_wideFrames; if (fw.width > g_maxW) g_maxW = fw.width; if (fw.height > g_maxH) g_maxH = fw.height; } } if (std::getenv("WST_YMTRACE")) { static unsigned ymf = 0; const auto& y = m.ym(); { static std::int16_t bb[20000]; static double eY = 0, eD = 0; if (lastVbl % 300 == 0 && lastVbl) { std::printf("RMS f%llu ym=%.0f dma=%.0f\n", (unsigned long long)lastVbl, std::sqrt(eY / 300.0 / 800), std::sqrt(eD / 300.0 / 800)); eY = eD = 0; } std::size_t k = m.ym().drain(bb, 20000); for (std::size_t i = 0; i < k; ++i) eY += double(bb[i]) * bb[i] / 800 * 0 + double(bb[i]) * bb[i] / 1; k = m.steAudio().drain(bb, 10000); for (std::size_t i = 0; i < 2 * k; ++i) eD += double(bb[i]) * bb[i] / 2; } bool aud = false; for (int c = 0; c < 3; ++c) if ((y.reg(8 + c) & 31) && (!(y.reg(7) & (1 << c)) || !(y.reg(7) & (8 << c)))) aud = true; if (aud) ++ymf; if (lastVbl % 300 == 0) { const auto& a = m.steAudio(); std::printf("DMA play=%d rate=%u master=%u cnt=%06X s=%06X e=%06X\n", (int)a.playing(), a.sampleRate(), a.volumeMaster(), a.counter(), a.frameStart(), a.frameEnd()); } if (lastVbl % 300 == 0) std::printf("YM f%llu audibleFrames=%u r7=%02X vol=%02X %02X %02X per=%u,%u,%u\n", (unsigned long long)lastVbl, ymf, y.reg(7), y.reg(8), y.reg(9), y.reg(10), y.tonePeriod(0), y.tonePeriod(1), y.tonePeriod(2)); } } if (kf && m.vblCount() == kf) { m.ikbd().keyEvent(std::uint8_t(kc), true); kf = 1010; kc |= 0x1000; } else if (kf && kf == 1010 && m.vblCount() == kf) { m.ikbd().keyEvent(std::uint8_t(kc), false); kf = 0; } { static std::vector<unsigned> ks; static bool init = false; static std::uint64_t lastV = ~0ull; if (!init) { init = true; if (const char* e = std::getenv("WST_KEYS")) for (const char* p = e; *p;) { char* q; ks.push_back(unsigned(std::strtoul(p, &q, 16))); p = *q ? q + 1 : q; } } const std::uint64_t kb = std::getenv("WST_KEYF") ? std::strtoull(std::getenv("WST_KEYF"), nullptr, 10) : 1000; const std::uint64_t v = m.vblCount(); if (v != lastV) { lastV = v; for (std::size_t i = 0; i < ks.size(); ++i) { if (v == kb + 100 * i) m.ikbd().keyEvent(std::uint8_t(ks[i]), true); if (v == kb + (std::getenv("WST_HOLD") ? unsigned(std::atoi(std::getenv("WST_HOLD"))) : 10u) + 100 * i) m.ikbd().keyEvent(std::uint8_t(ks[i]), false); } } }
        if (jf && m.vblCount() == jf) { m.ikbd().joystick(jp, 0x80); jf = 0; } m.executeInstructions(1000); if (wantHist && m.vblCount() >= histFrom) ++pcHist[m.getPC() & 0xFFFFFE]; }
    if (std::getenv("WST_DASM")) {
        std::uint32_t pc = std::getenv("WST_DASM")[0] == 0x31 ? m.getPC0() : std::strtoul(std::getenv("WST_DASM"), nullptr, 16);
        for (int i = 0; i < 80; ++i) { int len = 0; std::string s = m.disassemble("%p: %i", pc, &len); std::printf("%s\n", s.c_str()); pc += len ? len : 2; }
    }
    if (std::getenv("WST_DBG")) { std::printf("4BA=%u v69=%llu v28=%llu v26=%llu v70=%llu SR=%04X ipl-mfp=%d\n", m.read32(0x4BA), (unsigned long long)m.vectorCount(69), (unsigned long long)m.vectorCount(28), (unsigned long long)m.vectorCount(26), (unsigned long long)m.vectorCount(70), m.getSR(), (int)m.mfpInterruptPending()); for (int v=0; v<256; ++v) if (m.vectorCount(v)) std::printf(" vec%d=%llu", v, (unsigned long long)m.vectorCount(v)); std::puts(""); }
    if (std::getenv("WST_STACK")) { const std::uint32_t sp = m.getSP(); std::printf("SP=%06X:", sp); for (int i = 0; i < 24; ++i) std::printf(" %08X", m.read32(sp + 4 * i)); std::printf("\n"); }
    if (std::getenv("WST_MFP")) std::printf("GPIP=%02X DDR=%02X AER=%02X IERA=%02X IERB=%02X IMRA=%02X\n", m.read8(0xFFFA01), m.read8(0xFFFA05), m.read8(0xFFFA03), m.read8(0xFFFA07), m.read8(0xFFFA09), m.read8(0xFFFA13));
    if (const char* dm = std::getenv("WST_DUMP")) { const std::uint32_t a0 = std::uint32_t(std::strtoul(dm, nullptr, 16)); const char* c = std::strchr(dm, ':'); const unsigned n = c ? unsigned(std::strtoul(c + 1, nullptr, 16)) : 64; for (unsigned i = 0; i < n; ++i) std::printf("%s%02x", i % 16 ? " " : "\nD", m.read8(a0 + i)); std::printf("\n"); }
    if (std::getenv("WST_VID")) { std::printf("pal:"); for (int i = 0; i < 16; ++i) std::printf(" %03X", m.read16(0xFF8240 + 2 * i)); std::printf("\nbase=%02X%02X%02X res=%02X\n", m.read8(0xFF8201), m.read8(0xFF8203), m.read8(0xFF820D), m.read8(0xFF8260)); std::uint32_t b = (std::uint32_t(m.read8(0xFF8201)) << 16) | (std::uint32_t(m.read8(0xFF8203)) << 8) | m.read8(0xFF820D); unsigned nz = 0; for (std::uint32_t a = b; a < b + 32000; ++a) nz += m.read8(a) != 0; { std::printf("vram@base:"); for (unsigned i = 0; i < 64; ++i) std::printf(" %02x", m.read8(b + i)); std::printf("\n"); } std::printf("screen nonzero bytes=%u  820A=%02X 820F=%02X 8265=%02X cnt=%02X%02X%02X\n", nz, m.read8(0xFF820A), m.read8(0xFF820F), m.read8(0xFF8265), m.read8(0xFF8205), m.read8(0xFF8207), m.read8(0xFF8209)); }
    if (const char* pk = std::getenv("WST_PEEK")) std::printf("peek[%s]=%08X\n", pk, m.read32(std::strtoul(pk, nullptr, 16)));
    if (const char* fd = std::getenv("WST_FIND")) { const std::uint32_t v = std::uint32_t(std::strtoul(fd, nullptr, 16)); for (std::uint32_t a = 0x400; a < 0x70000; a += 2) if (m.read32(a) == v) std::printf("find %06X\n", a); }
    { std::vector<std::pair<unsigned, std::uint32_t>> v; for (auto& kv : pcHist) v.push_back({kv.second, kv.first}); std::sort(v.rbegin(), v.rend()); for (std::size_t i = 0; i < v.size() && i < 12; ++i) std::printf("pc %06X x%u\n", v[i].second, v[i].first); }
    const auto& fb = m.framebuffer();
    std::printf("dmaplay_frames=%u\n", dmaFrames);
    std::printf("wideframes=%u maxW=%u maxH=%u\n", g_wideFrames, g_maxW, g_maxH);
    for (unsigned n = 0; n < 8; n++) if (m.fdc().acsi().drive(n).present()) std::printf("acsi%u: %u sectors, reads=%u writes=%u\n", n, m.fdc().acsi().drive(n).sectors(), m.fdc().acsi().drive(n).reads, m.fdc().acsi().drive(n).writes);
    for (unsigned n = 0; n < 2; n++) if (m.ide().drive(n).present()) std::printf("ide%u: %u sectors, reads=%u writes=%u\n", n, m.ide().drive(n).sectors(), m.ide().drive(n).reads, m.ide().drive(n).writes);
    std::printf("frame=%llu %ux%u res=%d pc=%06X\n", (unsigned long long)fb.frameNumber, fb.width, fb.height,
                (int)m.shifter().resolution(), (unsigned)m.getPC());
    return wst::writePng(argv[3], fb.pixels.data(), fb.width, fb.height, wst::Framebuffer::kMaxWidth) ? 0 : 1;
}
