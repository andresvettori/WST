#include "atari_dma_fdc.h"
#include "paste_keys.h"
#include "clip_text.h"
#include "atari_ym2149.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

#define REQUIRE(condition) \
    do { if (!(condition)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

using wst::AtariDmaFdc;

static void wr16(AtariDmaFdc& f, std::uint32_t a, std::uint16_t v) { f.write(a, v >> 8); f.write(a + 1, v & 0xFF); }
static std::uint8_t rd(AtariDmaFdc& f, std::uint32_t a) { return f.read(a); }
static void setMode(AtariDmaFdc& f, std::uint16_t m) { wr16(f, 0xFF8606, m); }
static void cmd(AtariDmaFdc& f, std::uint8_t c) { setMode(f, 0x80); f.write(0xFF8605, c); }
static void setDma(AtariDmaFdc& f, std::uint32_t a) {
    f.write(0xFF860D, a & 0xFF); f.write(0xFF860B, (a >> 8) & 0xFF); f.write(0xFF8609, (a >> 16) & 0xFF);
}
static void setCount(AtariDmaFdc& f, unsigned n) { setMode(f, 0x90); f.write(0xFF8605, n); }
static void run(AtariDmaFdc& f, unsigned ms = 200) { f.tick(std::uint64_t(ms) * 8021); }

// 720K disk, 9 spt, 2 sides, 80 tracks; every byte = f(lba) so reads are checkable.
static std::vector<std::uint8_t> makeDisk() {
    std::vector<std::uint8_t> d(80 * 2 * 9 * 512);
    for (std::size_t s = 0; s < d.size() / 512; ++s) for (unsigned i = 0; i < 512; ++i) d[s * 512 + i] = (s * 7 + i) & 0xFF;
    d[0x18] = 9; d[0x1A] = 2;
    return d;
}

static int testFdc() {
    std::vector<std::uint8_t> ram(256 * 1024, 0xEE);
    AtariDmaFdc f; f.reset();
    f.setMemory(ram.data(), ram.size());
    f.setDriveSelect(0x05);                          // side bit=1 -> side 0, drive A (bit1 clear), B off
    REQUIRE(f.insertDisk(0, makeDisk()));
    REQUIRE(f.disk(0).tracks == 80 && f.disk(0).sides == 2 && f.disk(0).sectorsPerTrack == 9);

    // Restore: busy, then done with TRK0 and INTRQ.
    cmd(f, 0x00);
    setMode(f, 0x80);
    REQUIRE((rd(f, 0xFF8605) & 0x01) != 0);          // busy (read doesn't clear INTRQ model issue: still busy)
    run(f);
    REQUIRE(f.irq());
    const std::uint8_t st = rd(f, 0xFF8605);         // reading status clears INTRQ
    REQUIRE(!f.irq());
    REQUIRE((st & 0x01) == 0 && (st & 0x04) != 0 && (st & 0x80) != 0);   // bit 7 = motor on (WD1772)

    // Seek to track 5 with data register protocol.
    setMode(f, 0x86); f.write(0xFF8605, 5);          // data reg = 5
    cmd(f, 0x10);
    run(f);
    setMode(f, 0x82);
    REQUIRE(rd(f, 0xFF8605) == 5);                   // track register

    // Read sector 3, side 0, track 5 by DMA to $1000.
    setMode(f, 0x84); f.write(0xFF8605, 3);          // sector reg
    setDma(f, 0x1000);
    setMode(f, 0x190); setMode(f, 0x90);             // toggle R/W to reset DMA, select count
    setCount(f, 1);
    cmd(f, 0x80);
    REQUIRE(!f.irq());
    run(f);
    REQUIRE(f.irq());
    const std::size_t lba = (5 * 2 + 0) * 9 + 2;
    REQUIRE(ram[0x1000] == ((lba * 7) & 0xFF) && ram[0x11FF] == ((lba * 7 + 511) & 0xFF));
    REQUIRE(ram[0x1200] == 0xEE);                    // exactly 512 bytes moved
    REQUIRE(f.dmaAddress() == 0x1200 && f.sectorCount() == 0);
    setMode(f, 0x80); (void)rd(f, 0xFF8605);
    REQUIRE((rd(f, 0xFF8607) & 0x03) == 0x01);       // DMA status: no error, count zero

    // Multi-sector read (m flag): sectors 1..3 on side 1 (drive select side bit 0 -> side 1).
    f.setDriveSelect(0x04);
    setMode(f, 0x84); f.write(0xFF8605, 1);
    setDma(f, 0x4000);
    setMode(f, 0x190); setMode(f, 0x90); setCount(f, 3);
    cmd(f, 0x90);
    run(f);
    const std::size_t lba1 = (5 * 2 + 1) * 9;
    REQUIRE(ram[0x4000] == ((lba1 * 7) & 0xFF) && ram[0x4400] == (((lba1 + 2) * 7) & 0xFF));
    REQUIRE(f.sectorCount() == 0 && f.dmaAddress() == 0x4600);

    // Write sector 9 side 1 track 5 from RAM; image updated and dirty.
    for (unsigned i = 0; i < 512; ++i) ram[0x6000 + i] = static_cast<std::uint8_t>(0xA0 ^ i);
    setMode(f, 0x84); f.write(0xFF8605, 9);
    setDma(f, 0x6000);
    setMode(f, 0x90); setMode(f, 0x190); setCount(f, 1);
    setMode(f, 0x180); f.write(0xFF8605, 0xA0);
    run(f);
    REQUIRE(f.disk(0).data[(lba1 + 8) * 512 + 5] == (0xA0 ^ 5) && f.disk(0).dirty);

    // Record not found: sector 10 on a 9-sector track.
    setMode(f, 0x84); f.write(0xFF8605, 10);
    setDma(f, 0x7000);
    setMode(f, 0x190); setMode(f, 0x90); setCount(f, 1);
    cmd(f, 0x80);
    run(f);
    setMode(f, 0x80);
    REQUIRE((rd(f, 0xFF8605) & 0x10) != 0);

    // Force interrupt with no condition clears busy without INTRQ.
    cmd(f, 0x10); cmd(f, 0xD0);
    REQUIRE(!f.irq());
    run(f);

    // No disk in drive B: not ready + RNF on read.
    f.setDriveSelect(0x03 ^ 0x02 ^ 0x00 | 0x01);     // drive B selected (bit2 clear)
    f.setDriveSelect(0x03);                          // bit1 set (A off), bit2 clear (B on), side 0
    cmd(f, 0x80); run(f);
    setMode(f, 0x80);
    const std::uint8_t sb = rd(f, 0xFF8605);
    REQUIRE((sb & 0x80) != 0 && (sb & 0x10) != 0);
    return 0;
}

static int testYm() {
    wst::AtariYm2149 ym;
    // Port A round-trip (drive select bits).
    ym.write(0xFF8800, 14); ym.write(0xFF8802, 0x25);
    REQUIRE(ym.portA() == 0x25);
    ym.write(0xFF8800, 14);
    REQUIRE(ym.read(0xFF8800) == 0x25);
    // Registers masked on read: reg1 only low 4 bits.
    ym.write(0xFF8800, 1); ym.write(0xFF8802, 0xFF);
    ym.write(0xFF8800, 1);
    REQUIRE(ym.read(0xFF8800) == 0x0F);
    REQUIRE(ym.read(0xFF8802) == 0xFF);

    // Tone A: period 284 -> ~440 Hz (2 MHz / (16*284)); count zero crossings.
    wst::AtariYm2149 t;
    auto w = [&](unsigned r, unsigned v) { t.write(0xFF8800, r); t.write(0xFF8802, v); };
    w(0, 284 & 0xFF); w(1, 284 >> 8); w(7, 0x3E); w(8, 0x0F);
    t.tick(8021247);                                 // 1 second
    std::vector<std::int16_t> buf(wst::AtariYm2149::kSampleRate + 100);
    const std::size_t n = t.drain(buf.data(), buf.size());
    REQUIRE(n >= 47900 && n <= 48100);
    unsigned crossings = 0; bool prev = buf[0] > 3000;
    for (std::size_t i = 1; i < n; ++i) { const bool cur = buf[i] > 3000; if (cur && !prev) ++crossings; prev = cur; }
    REQUIRE(crossings >= 425 && crossings <= 455);   // ~440 Hz

    // Silence when volume 0 / mixer off.
    wst::AtariYm2149 s;
    s.write(0xFF8800, 7); s.write(0xFF8802, 0xFF);
    s.tick(800000);
    const std::size_t k = s.drain(buf.data(), buf.size());
    for (std::size_t i = 0; i < k; ++i) REQUIRE(buf[i] == 0);

    // Envelope shape 0x0E-style ramp changes level over time; noise toggles output.
    wst::AtariYm2149 e;
    auto we = [&](unsigned r, unsigned v) { e.write(0xFF8800, r); e.write(0xFF8802, v); };
    we(7, 0x3F ^ 0x01); we(0, 1); we(8, 0x10); we(11, 8); we(12, 0); we(13, 0x0C);  // saw up, loops
    e.tick(400000);
    const std::size_t m = e.drain(buf.data(), buf.size());
    int lo = 32767, hi = -32768;
    for (std::size_t i = 0; i < m; ++i) { lo = std::min<int>(lo, buf[i]); hi = std::max<int>(hi, buf[i]); }
    REQUIRE(hi > lo + 1000);
    return 0;
}

static int testMsa() {
    namespace fs = std::filesystem;
    auto raw = makeDisk();
    for (std::size_t i = 512 * 20; i < 512 * 30; ++i) raw[i] = 0;          // long run
    for (std::size_t i = 512 * 40; i < 512 * 40 + 100; ++i) raw[i] = 0xE5; // marker byte itself
    const auto packed = wst::msaPack(raw, 9, 2);
    REQUIRE(packed.size() < raw.size());
    std::vector<std::uint8_t> back;
    REQUIRE(wst::msaUnpack(packed, back));
    REQUIRE(back == raw);

    const fs::path dir = fs::temp_directory_path() / "wst_msa_test";
    fs::remove_all(dir); fs::create_directories(dir);
    const std::string msa = (dir / "g.msa").string(), side = (dir / "g.ovl").string();
    { std::ofstream o(msa, std::ios::binary); o.write((const char*)packed.data(), packed.size()); }

    AtariDmaFdc f; f.reset();
    REQUIRE(f.loadDisk(0, msa));
    REQUIRE(f.disk(0).msa && f.disk(0).data == raw);
    // Direct write-back: dirty sector repacked into the same .msa.
    f.insertDisk(1, {}, "");
    const_cast<wst::FloppyImage&>(f.disk(0)).data[1000] ^= 0xFF;
    const_cast<wst::FloppyImage&>(f.disk(0)).dirty = true;
    REQUIRE(f.flushDisk(0));
    AtariDmaFdc g; g.reset();
    REQUIRE(g.loadDisk(0, msa));
    REQUIRE(g.disk(0).data[1000] == (raw[1000] ^ 0xFF));
    // Overlay: original untouched, changes in the side file, reloaded next session.
    const auto before = fs::file_size(msa);
    AtariDmaFdc h; h.reset();
    REQUIRE(h.loadDisk(0, msa, false, side));
    const_cast<wst::FloppyImage&>(h.disk(0)).data[2000] = 0x42;
    const_cast<wst::FloppyImage&>(h.disk(0)).dirty = true;
    REQUIRE(h.flushDisk(0));
    REQUIRE(fs::file_size(msa) == before);
    AtariDmaFdc k; k.reset();
    REQUIRE(k.loadDisk(0, msa, false, side));
    REQUIRE(k.disk(0).data[2000] == 0x42);
    // Write protected: flush never writes, sector write reports WP.
    AtariDmaFdc w; w.reset();
    REQUIRE(w.loadDisk(0, msa, true));
    REQUIRE(w.disk(0).writeProtected);
    fs::remove_all(dir);
    return 0;
}

// Media change (drag and drop): an ejected drive reads write protected (what TOS watches), a disk goes back in writable.
static int testEject() {
    AtariDmaFdc f; f.reset();
    f.setDriveSelect(0x05);
    REQUIRE(f.insertDisk(0, makeDisk()));
    cmd(f, 0x00); run(f); setMode(f, 0x80);
    REQUIRE((rd(f, 0xFF8605) & 0x40) == 0);          // disk in, not protected
    REQUIRE(f.ejectDisk(0));
    REQUIRE(!f.disk(0).present());
    cmd(f, 0x00); run(f); setMode(f, 0x80);
    REQUIRE((rd(f, 0xFF8605) & 0x40) != 0);          // empty drive: WP set
    REQUIRE(f.insertDisk(0, makeDisk()));
    cmd(f, 0x00); run(f); setMode(f, 0x80);
    REQUIRE((rd(f, 0xFF8605) & 0x40) == 0);          // new disk: WP clear again -> TOS sees the change
    return 0;
}

static int testLayout() {
    // A UK-like table: Shift+2 is a double quote, Shift+' is @, # sits on 0x2B unshifted, backslash on 0x60.
    std::vector<std::uint8_t> rom(1024, 0);
    std::uint8_t* u = rom.data() + 100; std::uint8_t* s = u + 128;
    u[0x01] = s[0x01] = 0x1B; u[0x0E] = s[0x0E] = 8; u[0x0F] = s[0x0F] = 9; u[0x1C] = s[0x1C] = 13; u[0x39] = s[0x39] = ' ';
    for (int k = 0; k < 9; ++k) u[0x02 + k] = std::uint8_t('1' + k);
    u[0x0B] = '0'; s[0x03] = '"'; u[0x28] = '\''; s[0x28] = '@'; u[0x2B] = '#'; s[0x2B] = '~'; u[0x60] = '\\'; s[0x60] = '|';
    const char* low = "qwertyuiop"; for (int k = 0; k < 10; ++k) { u[0x10 + k] = std::uint8_t(low[k]); s[0x10 + k] = std::uint8_t(low[k] - 32); }
    const char* mid = "asdfghjkl"; for (int k = 0; k < 9; ++k) { u[0x1E + k] = std::uint8_t(mid[k]); s[0x1E + k] = std::uint8_t(mid[k] - 32); }
    const char* bot = "zxcvbnm"; for (int k = 0; k < 7; ++k) { u[0x2C + k] = std::uint8_t(bot[k]); s[0x2C + k] = std::uint8_t(bot[k] - 32); }
    wst::KeyLayout lay;
    REQUIRE(wst::findKeyLayout(rom.data(), rom.size(), lay) && lay.valid);
    std::vector<wst::KeyEv> k;
    REQUIRE(wst::textToKeys("\"@#\\", k, &lay) == 0);
    const std::uint8_t want[][2] = {{0x2A,1},{0x03,1},{0x03,0},{0x2A,0},     // " = Shift+2
                                    {0x2A,1},{0x28,1},{0x28,0},{0x2A,0},     // @ = Shift+'
                                    {0x2B,1},{0x2B,0},                       // # = the 0x2B key
                                    {0x60,1},{0x60,0}};                      // backslash = the 0x60 key
    REQUIRE(k.size() == sizeof want / sizeof want[0]);
    for (std::size_t i = 0; i < k.size(); ++i) REQUIRE(k[i].sc == want[i][0] && k[i].down == (want[i][1] != 0));
    return 0;
}

static int testClipText() {
    REQUIRE(wst::utf8ToAtari("a\nb\r\nc") == "a\r\nb\r\nc");                // LF and CRLF become CR LF
    REQUIRE(wst::utf8ToAtari("caf\xC3\xA9 \xC3\x9F \xE2\x82\xAC") == std::string("caf\x82 \x9E ?"));   // e-acute, sharp s, euro (no ST glyph)
    REQUIRE(wst::atariToUtf8("a\r\nb\rc\nd") == "a\nb\nc\nd");
    REQUIRE(wst::atariToUtf8("\x84\x81\x1A garbage") == "\xC3\xA4\xC3\xBC");  // a-umlaut u-umlaut, stops at the CP/M end marker
    const std::string round = "Ma\xC3\xB1" "ana \xC2\xA3 \xC3\x91";
    REQUIRE(wst::atariToUtf8(wst::utf8ToAtari(round)) == round);
    return 0;
}

static int testPasteKeys() {
    std::vector<wst::KeyEv> k;
    REQUIRE(wst::textToKeys("aB 1!\n\tz?~\xC3\xA9", k) == 1);          // the accented letter has no key
    const std::uint8_t want[][2] = {{0x1E,1},{0x1E,0},                    // a
                                    {0x2A,1},{0x30,1},{0x30,0},{0x2A,0},  // B = Shift+b
                                    {0x39,1},{0x39,0},                    // space
                                    {0x02,1},{0x02,0},                    // 1
                                    {0x2A,1},{0x02,1},{0x02,0},{0x2A,0},  // ! = Shift+1
                                    {0x1C,1},{0x1C,0},                    // newline -> Return
                                    {0x0F,1},{0x0F,0},                    // tab
                                    {0x2C,1},{0x2C,0},                    // z
                                    {0x2A,1},{0x35,1},{0x35,0},{0x2A,0},  // ? = Shift+/
                                    {0x2A,1},{0x29,1},{0x29,0},{0x2A,0}}; // ~ = Shift+`
    REQUIRE(k.size() == sizeof want / sizeof want[0]);
    for (std::size_t i = 0; i < k.size(); ++i) REQUIRE(k[i].sc == want[i][0] && k[i].down == (want[i][1] != 0));
    std::vector<wst::KeyEv> crlf; wst::textToKeys("a\r\nb", crlf);
    REQUIRE(crlf.size() == 6);                                           // CRLF is one Return
    return 0;
}

int main() {
    if (int rc = testPasteKeys()) return rc;
    if (int rc = testClipText()) return rc;
    if (int rc = testLayout()) return rc;
    if (int rc = testEject()) return rc;
    if (int rc = testFdc()) return rc;
    if (int rc = testYm()) return rc;
    if (int rc = testMsa()) return rc;
    std::puts("PASS phase F/E");
    return 0;
}
