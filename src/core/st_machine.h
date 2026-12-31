#pragma once

#include <cstdlib>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "Moira.h"
#include "atari_mfp.h"
#include "atari_nvram.h"
#include "atari_scc.h"
#include "atari_ncr5380.h"
#include "atari_shifter.h"
#include "atari_acia.h"
#include "atari_dma_fdc.h"
#include "atari_ide.h"
#include "atari_ste_audio.h"
#include "atari_ste_pads.h"
#include "natfeats.h"
#include "atari_ym2149.h"
#include "atari_blitter.h"

namespace wst {

class StMachine : public moira::Moira {
public:
    StMachine();
    void setMachine(std::uint32_t romSize);
    void setRamSize(std::size_t ramSize);
    void setTtRam(std::size_t bytes);   // TT-RAM (FastRAM) at $01000000; needs a 68020+ (32-bit bus)
    std::size_t ttRamSize() const { return ttRam_.size(); }
    // CPU model (Moira: 68000/68010 are cycle-exact, 68020+ approximate) and clock. The rest of the machine stays at 8 MHz:
    // a faster clock runs that many times more CPU cycles per video line (an approximation of the Mega STE's 16 MHz).
    bool isTt() const { return isTt_; }
    void setTt(bool tt) { isTt_ = tt; if (tt) isSte_ = true; }   // TT030 I/O map (also set by loadRom for TOS 3.x)
    void setCpu(moira::CPUModel model);
    void setCpuSpeed(double multiplier);   // 1.0 = 8 MHz
    double cpuSpeed() const { return cpuSpeed_; }

    bool loadRom(const std::string& path);

    void reset();
    std::size_t ramSize() const { return ram_.size(); }
    std::size_t mmuBankSize(bool bank0) const;
    std::uint8_t mmuLatch() const { return mmuLatch_; }
    int busWaitCycles(moira::u32 address, moira::u32 size) const;
    void advanceGlueCycles(std::uint64_t cycles);
    void mfpTick(std::uint64_t cpuCycles) { mfp_.tick(cpuCycles); }
    bool mfpInterruptPending() const { return mfp_.interruptPending(); }
    void setMonochrome(bool m) { mono_ = m; mfp_.setMonochrome(m); }
    void setMfpGPIP(unsigned line, bool level) { mfp_.setGPIPLine(line, level); }
    std::uint64_t hblCount() const { return hblCount_; }
    std::uint64_t vblCount() const { return vblCount_; }
    std::uint64_t executeInstructions(std::uint64_t count);
    // Host services (GEMDOS bridge): a cartridge image at $FA0000 and a PC hook that replaces the
    // instruction at an address in [lo, lo+len) by a host function (it must change the PC itself).
    void setCartridge(std::vector<std::uint8_t> image) { cart_ = std::move(image); }
    using PcHook = std::function<bool(StMachine&)>;
    void setPcHook(moira::u32 lo, moira::u32 len, PcHook hook) { hookLo_ = lo; hookLen_ = len; pcHook_ = std::move(hook); }
    // NatFeats (opcodes $7300 / $7301): off by default, as on a real machine they are illegal instructions. Enabling them with a network
    // backend adds the ETHERNET feature (FreeMiNT nfeth.xif driver).
    void enableNatFeats(std::unique_ptr<NetBackend> net);
    NatFeats* natFeats() { return nf_.get(); }
    std::uint8_t* ramData() { return ram_.data(); }
    moira::u32 romBase() const { return romBase_; }
    const std::vector<std::uint8_t>& romImage() const { return rom_; }

    // GLUE state (PAL: 313 lines x 512 cycles, DE on lines 63..262, cycles 56..375).
    static constexpr unsigned kCyclesPerLine = 512;
    static constexpr unsigned kLinesPerFrame = 313;
    // TT colour monitor: ~59.9 Hz (esp32ste: 521 lines x 257 bus cycles); here 261 lines x 512 cycles = 133632 cycles (59.86 Hz at 8 MHz), 200 doubled lines shown.
    static constexpr unsigned kTtLinesPerFrame = 261, kTtFirstDeLine = 34;
    unsigned linesPerFrame() const;   // TT: 261 lines (59.9 Hz), TT high 221 lines (70.7 Hz, esp32ste: 1000 lines x 113 cycles)
    static constexpr unsigned kFirstDeLine = 63;
    static constexpr unsigned kFirstDeLineTopOpen = 34;      // ASE V_START_60: the display starts 29 lines earlier when the top border is opened
    unsigned firstDeLine() const { if (isTt_) return kTtFirstDeLine; return topOpen_ ? kFirstDeLineTopOpen : kFirstDeLine; }
    static constexpr unsigned kLastDeLine = 262;
    static constexpr unsigned kLastDeLineBottomOpen = 307;   // ASE V_STOP_BOTTOM_OPEN (308) - 1: safety limit of an opened bottom border
    unsigned lastDeLine() const { if (isTt_) return kTtFirstDeLine + 199; return bottomOpen_ ? kLastDeLineBottomOpen : kLastDeLine; }
    static constexpr unsigned kDeStartCycle = 56;
    static constexpr unsigned kDeEndCycle = 376;
    bool deActive() const;
    bool lineHasDisplay() const;
    unsigned estDeStart() const;
    unsigned glueLine() const { return glueLine_; }
    std::uint64_t glueAccumulator() const { return glueCycleAccumulator_; }
    // Beam position (cycle of the line) of the bus access being executed: the line cycle at the start of the instruction plus the clock inside it.
    unsigned glueLineCycle() const { return static_cast<unsigned>(glueCycleAccumulator_ + (const_cast<StMachine*>(this)->getClock() - instrStart_)); }
    AtariIkbd& ikbd() { return acia_.ikbd(); }
    AtariAcia& acia() { return acia_; }
    AtariDmaFdc& fdc() { return dmaFdc_; }
    AtariIde& ide() { return ide_; }
    AtariYm2149& ym() { return ym2149_; }
    AtariSteAudio& steAudio() { return steAudio_; }
    AtariStePads& stePads() { return stePads_; }
    // Mixed stereo output (YM2149 + STE DMA sound) at 48 kHz.
    std::size_t drainAudio(std::int16_t* stereo, std::size_t maxFrames);
    bool aciaIrq() const { return acia_.irq(); }
    const Framebuffer& framebuffer() const { return ttShown_ ? ttFrame_ : shifter_.framebuffer(); }
    const AtariShifter& shifter() const { return shifter_; }
    bool hblLatched() const { return hblPending_; }
    bool vblLatched() const { return vblPending_; }
    std::uint64_t totalCycles() const { return totalCycles_; }
    std::uint64_t vectorCount(unsigned nr) const { return nr < 256 ? vectorCounts_[nr] : 0; }
    // Recompute CPU IPL from MFP (6) > VBL (4) > HBL (2).
    void updateIpl();

    moira::u8 rd8(moira::u32 addr) const;
    void wr8(moira::u32 addr, moira::u8 val) const;
    void alignBus(moira::u32 addr) const;
    bool aseBus_ = std::getenv("WST_ASEBUS") != nullptr;
    moira::u8 read8(moira::u32 addr) const override;
    moira::u16 read16(moira::u32 addr) const override;
    moira::u32 read32(moira::u32 addr) const override;
    void write8(moira::u32 addr, moira::u8 val) const override;
    void write16(moira::u32 addr, moira::u16 val) const override;
    void write32(moira::u32 addr, moira::u32 val) const override;
    bool ciin(moira::u32 addr) const override { return maskAddr(addr) >= 0xF00000u; }   // 68030 data/instruction cache must not hold I/O registers (IDE $F00000, MFP, shifter...)
    void willInterrupt(moira::u8 level) override;
    void didJumpToVector(int nr, moira::u32 addr) override;
    moira::IrqMode readIrqVector(moira::u8 level, moira::u8 *vector) const override;

private:
    enum class AddressRegion {
        VectorMirror,
        Ram,
        TtRam,
        Rom,
        Cartridge,
        OpenBus,
        Mfp,
        Mfp2,
        Nvram,
        Scc,
        Ncr,
        Acia,
        DmaFdc,
        Ide,
        SteAudio,
        Ym2149,
        Shifter,
        SteShadow,
        Blitter,
        GenericPorts,
        Void,
        BusError
    };

    AddressRegion classifyAddress(moira::u32 address) const;
    struct BlitBus : BlitterBus {
        StMachine* m;
        explicit BlitBus(StMachine* machine) : m(machine), start(static_cast<unsigned>(machine->glueCycleAccumulator_ + (machine->getClock() - machine->instrStart_))) {}
        unsigned start;      // beam cycle in the line when the blit started; each bus access takes 4 more
        unsigned acc = 0;    // accesses made so far
        std::uint16_t read16(std::uint32_t a) override;
        void write16(std::uint32_t a, std::uint16_t v) override;
    };

    std::vector<std::uint8_t> ram_;
    std::vector<std::uint8_t> ttRam_;
    std::uint32_t addrMask_ = 0xFFFFFF;
    bool cpu32_ = false;
    void updateAddressMask();
    moira::u32 maskAddr(moira::u32 a) const { return a >= 0x80000000u ? (a & 0xFFFFFFu) : (a & addrMask_); }   // $FFFFxxxx = I/O as on the TT/Falcon; upper half of the space is not decoded (TOS 2.06 and ST software use high-byte flags in addresses)
    std::vector<std::uint8_t> cart_;
    PcHook pcHook_;
    std::unique_ptr<NatFeats> nf_;
    std::uint64_t nfPoll_ = 0;
    bool handleNatFeat(unsigned op);
    moira::u32 hookLo_ = 0, hookLen_ = 0;
    std::vector<std::uint8_t> rom_;
    moira::u32 romBase_ = 0xFC0000;
    bool isSte_ = false;
    bool isTt_ = false;   // Atari TT030 I/O map (TOS 3.xx ROM): SCU, SCSI, SCC, NVRAM, TT palette/mode, MFP2 as plain registers for now
    mutable Framebuffer ttFrame_;   // TT medium/low/high picture (own size and stride)
    bool ttShown_ = false;
    void renderTtFrame();
    mutable std::uint8_t mmuLatch_ = 0;
    std::vector<std::uint8_t> ports_;
    mutable AtariMfp mfp_;
    mutable AtariMfp mfp2_;   // TT second MFP ($FFFA81): serial/SCC baud timers
    mutable AtariNvram nvram_;   // TT NVRAM/RTC (MC146818)
    mutable AtariScc scc_;       // TT SCC (Z8530), register level
    mutable AtariNcr5380 ncr_;   // TT SCSI initiator, no targets
    bool mono_ = false;
    mutable AtariShifter shifter_;
    mutable AtariAcia acia_;
    mutable AtariDmaFdc dmaFdc_;
    mutable AtariIde ide_;
    mutable AtariSteAudio steAudio_;
    mutable AtariStePads stePads_;
    mutable AtariYm2149 ym2149_;
    mutable AtariBlitter blitter_;
    mutable std::uint64_t glueCycleAccumulator_ = 0;
    mutable unsigned glueLine_ = 0;
    // Horizontal overscan: the 50/60 Hz writes of the current line (cycle, value) decide where its display window starts/stops (as ASE VideoTiming).
    mutable std::vector<std::pair<unsigned, std::uint8_t>> lineSync_;
    mutable std::uint8_t syncAtLineStart_ = 2;
    mutable unsigned lineDeStart_ = 56, lineDeStop_ = 376;
    mutable bool rightOpenPending_ = false;
    mutable bool blankThis_ = false;   // this line shows nothing and does not advance the video counter (hi-res pulse 50..10 cycles before the previous line end)
    mutable bool wordAccess_ = false;   // inside a 16-bit write (YM wait states differ for byte accesses)
    mutable bool hiLeftOpenNext_ = false, hiLeftOpenThis_ = false;   // right border opened by high resolution -> next line opens its left border
    mutable std::vector<std::pair<unsigned, std::uint8_t>> lineRes_;   // $FF8260 writes of the current line (cycle, value)
    mutable std::uint8_t resAtLineStart_ = 0;
    mutable unsigned lineLen_ = 512;                // 512 (50 Hz) or 508 (60 Hz): latched at cycle 56
    mutable bool timerBPending_ = false;
    mutable unsigned timerBAt_ = 0;
    static constexpr unsigned kTimerBDelay = 24;    // Timer B sees the display stop 24 cycles after it (Hatari / ASE)
    mutable bool wideLeftNext_ = false, wideLeftAtLineStart_ = false;   // STE: 16 extra pixels on the left ($FF8264 = 0 right after a non-zero $FF8265)
    mutable unsigned last8265_ = 0; mutable long long last8265Clock_ = 0;
    bool lineLatched60() const;
    bool detectLeftOpenByRes() const;
    bool blankNextLine() const;
    bool rightOpenByHi() const;
    int stabiliserShift() const;
    bool blankEarlyHi() const;
    void applyLineEndTricks();
    unsigned stopMiddleCycle() const;
    bool is60At(unsigned cycle) const;
    bool detectLeftOpen() const;
    void renderDisplayLine();
    mutable bool topOpen_ = false;      // overscan: a 60 Hz pulse around line 34 while the display is off started it early (reset every frame)
    mutable bool bottomOpen_ = false;   // overscan: a 60 Hz pulse around the 50 Hz stop line kept the display on (reset every frame)
    mutable bool hblPending_ = false;
    mutable bool vblPending_ = false;
    mutable std::uint64_t totalCycles_ = 0;
    double cpuSpeed_ = 1.0, cpuSpeedFrac_ = 0.0;
    mutable unsigned pendingWait_ = 0;
    mutable moira::i64 instrStart_ = 0;
    mutable int blitBeam_ = -1;   // beam cycle override while the blitter writes video registers
    mutable unsigned blitDebt_ = 0;   // blitter turn time from line ends, charged at the next instruction
    int lastPairFam_ = 0;             // 68000 pairing: family and raw cycles of the previous instruction
    long long lastPairCycles_ = 0;
    std::array<std::uint64_t, 256> vectorCounts_{};
    mutable std::uint64_t hblCount_ = 0;
    mutable std::uint64_t vblCount_ = 0;
    mutable std::set<moira::u32> loggedReads_;
    mutable std::set<moira::u32> loggedWrites_;
    mutable unsigned loggedMmioReadCount_ = 0;
    mutable unsigned loggedMmioWriteCount_ = 0;

    void logMmioRead(moira::u32 addr) const;
    void logMmioWrite(moira::u32 addr, moira::u8 val) const;
    void logUnmapped(moira::u32 addr, bool write) const;
};

} // namespace wst
