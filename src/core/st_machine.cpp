#include "st_machine.h"

#include <fstream>
#include <stdexcept>

namespace wst {

namespace {

constexpr std::size_t kRamSize = 1024 * 1024;
constexpr moira::u32 kRomBase = 0xFC0000;
constexpr moira::u32 kSteRomBase = 0xE00000;
constexpr moira::u32 kPortsBase = 0xFF8000;
constexpr moira::u32 kPortsEnd = 0xFFFEFF;
constexpr moira::u32 kAddressSpaceMask = 0xFFFFFF;
constexpr unsigned kMaxMmioLogEntries = 32;

} // namespace

StMachine::StMachine() : ram_(kRamSize), ports_(kPortsEnd - kPortsBase + 1) {
    setModel(moira::CPUModel::M68000);
}

void StMachine::setMachine(std::uint32_t romSize) {
    isSte_ = romSize >= 256 * 1024;
    romBase_ = isSte_ ? kSteRomBase : kRomBase;
}

bool StMachine::loadRom(const std::string& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        return false;
    }

    const auto size = input.tellg();
    if (size < 0) {
        return false;
    }

    rom_.resize(static_cast<std::size_t>(size));
    input.seekg(0, std::ios::beg);
    if (!input.read(reinterpret_cast<char*>(rom_.data()), static_cast<std::streamsize>(rom_.size()))) {
        rom_.clear();
        return false;
    }

    setMachine(static_cast<std::uint32_t>(rom_.size()));
    return true;
}

void StMachine::reset() {
    if (rom_.size() < 8) {
        throw std::runtime_error("ROM is not loaded or is too small");
    }

    mfp_.reset();
    shifter_.reset();
    acia_.reset();
    dmaFdc_.reset();
    steAudio_.reset();
    ym2149_.reset();
    Moira::reset();
}

std::uint64_t StMachine::executeInstructions(std::uint64_t count) {
    std::uint64_t executed = 0;
    for (; executed < count; ++executed) {
        const auto clockBefore = getClock();
        execute();
        const auto elapsed = getClock() - clockBefore;
        const auto cpuCycles = elapsed > 0 ? static_cast<std::uint64_t>(elapsed) : 0;
        mfp_.tick(cpuCycles);
        glueCycleAccumulator_ += cpuCycles;

        constexpr std::uint64_t kCyclesPerPalLine = 512;
        while (glueCycleAccumulator_ >= kCyclesPerPalLine) {
            glueCycleAccumulator_ -= kCyclesPerPalLine;
            hblPending_ = true;
            hblInterruptCycles_ = 64;
            ++glueLine_;
            if (glueLine_ >= 313) {
                glueLine_ = 0;
                vblPending_ = true;
                vblInterruptCycles_ = 64;
            }
        }

        if (hblInterruptCycles_ > 0) --hblInterruptCycles_;
        if (vblInterruptCycles_ > 0) --vblInterruptCycles_;
        hblPending_ = hblInterruptCycles_ > 0;
        vblPending_ = vblInterruptCycles_ > 0;

        if (mfp_.interruptPending()) {
            setIPL(6);
        } else if (vblPending_) {
            setIPL(4);
        } else if (hblPending_) {
            setIPL(2);
        } else {
            setIPL(0);
        }
    }
    return executed;
}

void StMachine::willInterrupt(moira::u8 level) {
    if (level == 6) {
        mfp_.acknowledge();
    }
    setIPL(0);
}

void StMachine::didJumpToVector(int nr, moira::u32 addr) {
    std::printf("Exception vector %d -> $%06X PC=$%06X\n",
                nr, static_cast<unsigned>(addr & 0xFFFFFF),
                static_cast<unsigned>(getPC() & 0xFFFFFF));
}

moira::u8 StMachine::read8(moira::u32 addr) const {
    addr &= kAddressSpaceMask;

    // The ST mirrors the first eight ROM bytes (reset SSP/PC) at address zero.
    if (addr < 8 && !rom_.empty()) {
        return rom_[addr];
    }

    if (addr < ram_.size()) {
        return ram_[addr];
    }
    if (addr >= romBase_ && addr - romBase_ < rom_.size()) {
        return rom_[addr - romBase_];
    }

    // 256K ROMs are decoded at $E00000 and leave the $FC0000 ST ROM window
    // decoded but empty; reads float/open bus rather than faulting.
    if (isSte_ && addr >= kRomBase && addr < 0xFF0000) {
        return 0xFF;
    }

    if (mfp_.handles(addr)) {
        return mfp_.read(addr);
    }
    if (acia_.handles(addr)) {
        return acia_.read(addr);
    }
    if (dmaFdc_.handles(addr)) {
        return dmaFdc_.read(addr);
    }
    if (steAudio_.handles(addr)) return steAudio_.read(addr);
    if (ym2149_.handles(addr)) return ym2149_.read(addr);
    if ((addr >= 0xFF8C00 && addr <= 0xFF8FFF) ||
        (addr >= 0xFF9200 && addr <= 0xFF93FF)) {
        return 0;
    }
    if (shifter_.handlesRead(addr)) {
        return shifter_.read(addr);
    }

    if (addr >= kPortsBase && addr <= kPortsEnd) {
        logMmioRead(addr);
        return ports_[addr - kPortsBase];
    }

    // Cartridge port: decoded ROM/open-bus region, reads float to FF.
    if (addr >= 0xFA0000 && addr < kRomBase) {
        return 0xFF;
    }

    if (addr >= kPortsEnd + 1) {
        logUnmapped(addr, false);
        throw moira::BusError(addr);
    }

    if (addr >= 0x400000 && addr < kPortsBase) {
        logUnmapped(addr, false);
        throw moira::BusError(addr);
    }
    return 0;
}

moira::u16 StMachine::read16(moira::u32 addr) const {
    return static_cast<moira::u16>(read8(addr) << 8 | read8(addr + 1));
}

moira::u32 StMachine::read32(moira::u32 addr) const {
    return static_cast<moira::u32>(read16(addr)) << 16 | read16(addr + 2);
}

void StMachine::write8(moira::u32 addr, moira::u8 val) const {
    addr &= kAddressSpaceMask;
    if (addr < 8) {
        logUnmapped(addr, true);
        throw moira::BusError(addr);
    }

    if (addr < ram_.size()) {
        const_cast<std::vector<std::uint8_t>&>(ram_)[addr] = val;
        return;
    }

    if (addr >= romBase_ && addr - romBase_ < rom_.size()) {
        logUnmapped(addr, true);
        throw moira::BusError(addr);
    }

    if (isSte_ && addr >= kRomBase && addr < 0xFF0000) {
        return;
    }

    if (mfp_.handles(addr)) {
        mfp_.write(addr, val);
        return;
    }
    if (acia_.handles(addr)) {
        acia_.write(addr, val);
        return;
    }
    if (dmaFdc_.handles(addr)) {
        dmaFdc_.write(addr, val);
        return;
    }
    if (steAudio_.handles(addr)) { steAudio_.write(addr, val); return; }
    if (ym2149_.handles(addr)) { ym2149_.write(addr, val); return; }
    if ((addr >= 0xFF8C00 && addr <= 0xFF8FFF) ||
        (addr >= 0xFF9200 && addr <= 0xFF93FF)) {
        return;
    }
    if (shifter_.handlesWrite(addr)) {
        shifter_.write(addr, val);
        return;
    }

    if (addr >= kPortsBase && addr <= kPortsEnd) {
        logMmioWrite(addr, val);
        const_cast<std::vector<std::uint8_t>&>(ports_)[addr - kPortsBase] = val;
        return;
    }

    if (addr >= 0xFA0000 && addr < kRomBase) {
        return;
    }

    if (addr >= kPortsEnd + 1) {
        logUnmapped(addr, true);
        throw moira::BusError(addr);
    }

    if (addr >= 0x400000 && addr < kPortsBase) {
        logUnmapped(addr, true);
        throw moira::BusError(addr);
    }
}

void StMachine::write16(moira::u32 addr, moira::u16 val) const {
    write8(addr, static_cast<moira::u8>(val >> 8));
    write8(addr + 1, static_cast<moira::u8>(val));
}

void StMachine::write32(moira::u32 addr, moira::u32 val) const {
    write16(addr, static_cast<moira::u16>(val >> 16));
    write16(addr + 2, static_cast<moira::u16>(val));
}

void StMachine::logMmioRead(moira::u32 addr) const {
    if (loggedReads_.insert(addr).second && loggedMmioReadCount_++ < kMaxMmioLogEntries) {
        std::printf("MMIO read  $%06X PC=$%06X\n",
                    static_cast<unsigned>(addr),
                    static_cast<unsigned>(getPC()));
    }
}

void StMachine::logMmioWrite(moira::u32 addr, moira::u8 val) const {
    if (loggedWrites_.insert(addr).second && loggedMmioWriteCount_++ < kMaxMmioLogEntries) {
        std::printf("MMIO write $%06X = $%02X PC=$%06X\n",
                    static_cast<unsigned>(addr),
                    static_cast<unsigned>(val),
                    static_cast<unsigned>(getPC()));
    }
}

void StMachine::logUnmapped(moira::u32 addr, bool write) const {
    static unsigned count = 0;
    if (count++ < kMaxMmioLogEntries) {
        std::printf("Unmapped %s $%06X PC=$%06X\n",
                    write ? "write" : "read",
                    static_cast<unsigned>(addr & kAddressSpaceMask),
                    static_cast<unsigned>(getPC()));
    }
}

} // namespace wst
