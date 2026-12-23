#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include "Moira.h"
#include "atari_mfp.h"
#include "atari_shifter.h"
#include "atari_acia.h"
#include "atari_dma_fdc.h"
#include "atari_ste_audio.h"

namespace wst {

class StMachine : public moira::Moira {
public:
    StMachine();
    void setMachine(std::uint32_t romSize);
    void setRamSize(std::size_t ramSize);

    bool loadRom(const std::string& path);

    void reset();
    std::size_t ramSize() const { return ram_.size(); }
    std::size_t mmuBankSize(bool bank0) const;
    std::uint8_t mmuLatch() const { return mmuLatch_; }
    int busWaitCycles(moira::u32 address, moira::u32 size) const;
    void advanceGlueCycles(std::uint64_t cycles);
    void mfpTick(std::uint64_t cpuCycles) { mfp_.tick(cpuCycles); }
    bool mfpInterruptPending() const { return mfp_.interruptPending(); }
    void setMfpGPIP(unsigned line, bool level) { mfp_.setGPIPLine(line, level); }
    std::uint64_t hblCount() const { return hblCount_; }
    std::uint64_t vblCount() const { return vblCount_; }
    std::uint64_t executeInstructions(std::uint64_t count);

    moira::u8 read8(moira::u32 addr) const override;
    moira::u16 read16(moira::u32 addr) const override;
    moira::u32 read32(moira::u32 addr) const override;
    void write8(moira::u32 addr, moira::u8 val) const override;
    void write16(moira::u32 addr, moira::u16 val) const override;
    void write32(moira::u32 addr, moira::u32 val) const override;
    void willInterrupt(moira::u8 level) override;
    void didJumpToVector(int nr, moira::u32 addr) override;
    moira::IrqMode readIrqVector(moira::u8 level, moira::u8 *vector) const override;

private:
    enum class AddressRegion {
        VectorMirror,
        Ram,
        Rom,
        Cartridge,
        OpenBus,
        Mfp,
        Acia,
        DmaFdc,
        SteAudio,
        Ym2149,
        Shifter,
        SteShadow,
        GenericPorts,
        Void,
        BusError
    };

    AddressRegion classifyAddress(moira::u32 address) const;

    std::vector<std::uint8_t> ram_;
    std::vector<std::uint8_t> rom_;
    moira::u32 romBase_ = 0xFC0000;
    bool isSte_ = false;
    mutable std::uint8_t mmuLatch_ = 0;
    std::vector<std::uint8_t> ports_;
    mutable AtariMfp mfp_;
    mutable AtariShifter shifter_;
    mutable AtariAcia acia_;
    mutable AtariDmaFdc dmaFdc_;
    mutable AtariSteAudio steAudio_;
    mutable AtariYm2149 ym2149_;
    mutable std::uint64_t glueCycleAccumulator_ = 0;
    mutable unsigned glueLine_ = 0;
    mutable bool hblPending_ = false;
    mutable bool vblPending_ = false;
    mutable unsigned hblInterruptCycles_ = 0;
    mutable unsigned vblInterruptCycles_ = 0;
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
