// wst_frame_dump <rom> <frames> <out.png> [ramKB] : run N frames headless, dump framebuffer.
#include "st_machine.h"
#include "png_writer.h"
#include "host_floppy.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <filesystem>
#include <vector>

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: wst_frame_dump rom frames out.png [ramKB]\n"); return 2; }
    wst::StMachine m;
    if (!m.loadRom(argv[1])) { std::fprintf(stderr, "bad rom\n"); return 1; }
    if (argc > 4) m.setRamSize(std::strtoull(argv[4], nullptr, 10) * 1024);
    m.reset();
    if (const char* dsk = std::getenv("WST_DISK")) { if (!m.fdc().loadDisk(0, dsk)) { std::fprintf(stderr, "bad disk\n"); return 1; } }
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
    unsigned jp = 1, jf = 0; if (const char* j = std::getenv("WST_JOY")) { jp = unsigned(std::atoi(j)); jf = 1000; }   // WST_JOY=<port>: fire held from frame 1000
    while (m.vblCount() < frames) { if (kf && m.vblCount() == kf) { m.ikbd().keyEvent(std::uint8_t(kc), true); kf = 1010; kc |= 0x1000; } else if (kf && kf == 1010 && m.vblCount() == kf) { m.ikbd().keyEvent(std::uint8_t(kc), false); kf = 0; } if (jf && m.vblCount() == jf) { m.ikbd().joystick(jp, 0x80); jf = 0; } m.executeInstructions(1000); }
    if (std::getenv("WST_DASM")) {
        std::uint32_t pc = std::getenv("WST_DASM")[0] == 0x31 ? m.getPC0() : std::strtoul(std::getenv("WST_DASM"), nullptr, 16);
        for (int i = 0; i < 12; ++i) { int len = 0; std::string s = m.disassemble("%p: %i", pc, &len); std::printf("%s\n", s.c_str()); pc += len ? len : 2; }
    }
    if (std::getenv("WST_DBG")) { std::printf("4BA=%u v69=%llu v28=%llu v26=%llu v70=%llu SR=%04X ipl-mfp=%d\n", m.read32(0x4BA), (unsigned long long)m.vectorCount(69), (unsigned long long)m.vectorCount(28), (unsigned long long)m.vectorCount(26), (unsigned long long)m.vectorCount(70), m.getSR(), (int)m.mfpInterruptPending()); for (int v=0; v<256; ++v) if (m.vectorCount(v)) std::printf(" vec%d=%llu", v, (unsigned long long)m.vectorCount(v)); std::puts(""); }
    if (const char* pk = std::getenv("WST_PEEK")) std::printf("peek[%s]=%08X\n", pk, m.read32(std::strtoul(pk, nullptr, 16)));
    if (const char* fd = std::getenv("WST_FIND")) { const std::uint32_t v = std::uint32_t(std::strtoul(fd, nullptr, 16)); for (std::uint32_t a = 0x400; a < 0x70000; a += 2) if (m.read32(a) == v) std::printf("find %06X\n", a); }
    const auto& fb = m.framebuffer();
    std::printf("frame=%llu %ux%u res=%d pc=%06X\n", (unsigned long long)fb.frameNumber, fb.width, fb.height,
                (int)m.shifter().resolution(), (unsigned)m.getPC());
    return wst::writePng(argv[3], fb.pixels.data(), fb.width, fb.height, wst::Framebuffer::kMaxWidth) ? 0 : 1;
}
