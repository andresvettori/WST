#include "st_machine.h"

#include <algorithm>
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
    mmuLatch_ = 0x05;
    setModel(moira::CPUModel::M68000);
}

void StMachine::setMachine(std::uint32_t romSize) {
    isSte_ = romSize >= 256 * 1024;
    romBase_ = isSte_ ? kSteRomBase : kRomBase;
}

void StMachine::setRamSize(std::size_t ramSize) {
    if (ramSize > 4 * 1024 * 1024) {
        throw std::runtime_error("Unsupported ST RAM size");
    }
    ram_.assign(ramSize, 0);
    switch (ramSize) {
    case 512 * 1024: mmuLatch_ = 0x04; break;
    case 1024 * 1024: mmuLatch_ = 0x05; break;
    case 2 * 1024 * 1024: mmuLatch_ = 0x08; break;
    case 2560 * 1024: mmuLatch_ = 0x09; break;
    case 4 * 1024 * 1024: mmuLatch_ = 0x0A; break;
    default: mmuLatch_ = 0;
    }
}

std::size_t StMachine::mmuBankSize(bool bank0) const {
    const unsigned code = bank0 ? (mmuLatch_ >> 2) & 3 : mmuLatch_ & 3;
    switch (code) {
    case 0: return 128 * 1024;
    case 1: return 512 * 1024;
    case 2: return 2 * 1024 * 1024;
    default: return 4 * 1024 * 1024;
    }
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
    glueCycleAccumulator_ = 0;
    glueLine_ = 0;
    hblPending_ = vblPending_ = false;
    hblInterruptCycles_ = vblInterruptCycles_ = 0;
    hblCount_ = vblCount_ = 0;
    mmuLatch_ = ram_.size() == 512 * 1024 ? 0x04 :
                 ram_.size() == 1024 * 1024 ? 0x05 :
                 ram_.size() == 2 * 1024 * 1024 ? 0x08 :
                 ram_.size() == 2560 * 1024 ? 0x09 :
                 ram_.size() == 4 * 1024 * 1024 ? 0x0A : 0;
    std::fill(ram_.begin(), ram_.end(), 0);
    if (ram_.size() > 0x430) {
        const auto put32 = [this](std::size_t address, moira::u32 value) {
            ram_[address] = static_cast<std::uint8_t>(value >> 24);
            ram_[address + 1] = static_cast<std::uint8_t>(value >> 16);
            ram_[address + 2] = static_cast<std::uint8_t>(value >> 8);
            ram_[address + 3] = static_cast<std::uint8_t>(value);
        };
        put32(0x420, 0x752019F3);
        put32(0x424, 0x237698AA);
        ram_[0x424] = mmuLatch_;
        put32(0x428, 0x5555AAAA);
        put32(0x42E, static_cast<moira::u32>(ram_.size()));
    }
    Moira::reset();
}

StMachine::AddressRegion StMachine::classifyAddress(moira::u32 address) const {
    address &= kAddressSpaceMask;
    if (address < 8) return AddressRegion::VectorMirror;
    if (address < 0x400000) return AddressRegion::Ram;
    if (address >= romBase_ && address - romBase_ < rom_.size()) return AddressRegion::Rom;

    if (mfp_.handles(address)) return AddressRegion::Mfp;
    if (acia_.handles(address)) return AddressRegion::Acia;
    if (dmaFdc_.handles(address)) return AddressRegion::DmaFdc;
    if (steAudio_.handles(address)) return AddressRegion::SteAudio;
    if (ym2149_.handles(address)) return AddressRegion::Ym2149;
    if (shifter_.handlesRead(address)) return AddressRegion::Shifter;
    if ((address >= 0xFF8C00 && address <= 0xFF8FFF) ||
        (address >= 0xFF9200 && address <= 0xFF93FF)) return AddressRegion::SteShadow;

    if (isSte_ && address >= kRomBase && address < 0xFF0000) return AddressRegion::OpenBus;
    if (address >= 0xFA0000 && address < kRomBase) return AddressRegion::Cartridge;
    if (address >= kPortsBase && address <= kPortsEnd) return AddressRegion::GenericPorts;

    if (address >= kPortsEnd + 1) return AddressRegion::BusError;
    if (address >= 0x400000 && address < kPortsBase) return AddressRegion::Void;
    return AddressRegion::BusError;
}

int StMachine::busWaitCycles(moira::u32 address, moira::u32 size) const {
    address &= kAddressSpaceMask;
    switch (classifyAddress(address)) {
    case AddressRegion::Ram:
        return address < ram_.size() ? 0 : 0;
    case AddressRegion::Rom:
        return 0;
    case AddressRegion::Mfp:
    case AddressRegion::Acia:
    case AddressRegion::DmaFdc:
    case AddressRegion::SteAudio:
    case AddressRegion::Ym2149:
    case AddressRegion::Shifter:
    case AddressRegion::GenericPorts:
        return size <= 2 ? 4 : 8;
    case AddressRegion::Void:
    case AddressRegion::BusError:
        return -1;
    default:
        return 0;
    }
}

std::uint64_t StMachine::executeInstructions(std::uint64_t count) {
    std::uint64_t executed = 0;
    for (; executed < count; ++executed) {
        const auto clockBefore = getClock();
        execute();
        const auto elapsed = getClock() - clockBefore;
        const auto cpuCycles = elapsed > 0 ? static_cast<std::uint64_t>(elapsed) : 0;
        mfp_.tick(cpuCycles);
        advanceGlueCycles(cpuCycles);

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

void StMachine::advanceGlueCycles(std::uint64_t cycles) {
    glueCycleAccumulator_ += cycles;
    constexpr std::uint64_t kCyclesPerPalLine = 512;
    while (glueCycleAccumulator_ >= kCyclesPerPalLine) {
        glueCycleAccumulator_ -= kCyclesPerPalLine;
        hblPending_ = true;
        hblInterruptCycles_ = 64;
        ++hblCount_;
        ++glueLine_;
        if (glueLine_ >= 313) {
            glueLine_ = 0;
            vblPending_ = true;
            vblInterruptCycles_ = 64;
            ++vblCount_;
        }
    }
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

moira::IrqMode StMachine::readIrqVector(moira::u8 level, moira::u8 *vector) const {
    if (level == 6) {
        *vector = const_cast<AtariMfp&>(mfp_).acknowledgeVector();
        return moira::IrqMode::USER;
    }
    return moira::IrqMode::AUTO;
}

moira::u8 StMachine::read8(moira::u32 addr) const {
    addr &= kAddressSpaceMask;
    if (addr >= 8 && addr < 0x800 && (getSR() & 0x2000) == 0) {
        throw moira::BusError(addr);
    }
    if (addr == 0xFF8001) {
        return mmuLatch_;
    }
    switch (classifyAddress(addr)) {
    case AddressRegion::VectorMirror:
        return rom_[addr];
    case AddressRegion::Ram:
        if (addr >= ram_.size()) return 0xFF;
        return ram_[addr];
    case AddressRegion::Rom:
        return rom_[addr - romBase_];
    case AddressRegion::Mfp:
        return mfp_.read(addr);
    case AddressRegion::Acia:
        return acia_.read(addr);
    case AddressRegion::DmaFdc:
        return dmaFdc_.read(addr);
    case AddressRegion::SteAudio:
        return steAudio_.read(addr);
    case AddressRegion::Ym2149:
        return ym2149_.read(addr);
    case AddressRegion::Shifter:
        return shifter_.read(addr);
    case AddressRegion::SteShadow:
        return 0;
    case AddressRegion::GenericPorts:
        logMmioRead(addr);
        return ports_[addr - kPortsBase];
    case AddressRegion::Cartridge:
    case AddressRegion::OpenBus:
        return 0xFF;
    case AddressRegion::Void:
        logUnmapped(addr, false);
        throw moira::BusError(addr);
    case AddressRegion::BusError:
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
    if (addr >= 8 && addr < 0x800 && (getSR() & 0x2000) == 0) {
        throw moira::BusError(addr);
    }
    if (addr == 0xFF8001) {
        mmuLatch_ = val;
        return;
    }
    switch (classifyAddress(addr)) {
    case AddressRegion::Ram:
        if (addr >= ram_.size()) return;
        const_cast<std::vector<std::uint8_t>&>(ram_)[addr] = val;
        return;
    case AddressRegion::Mfp:
        mfp_.write(addr, val);
        return;
    case AddressRegion::Acia:
        acia_.write(addr, val);
        return;
    case AddressRegion::DmaFdc:
        dmaFdc_.write(addr, val);
        return;
    case AddressRegion::SteAudio:
        steAudio_.write(addr, val);
        return;
    case AddressRegion::Ym2149:
        ym2149_.write(addr, val);
        return;
    case AddressRegion::Shifter:
        shifter_.write(addr, val);
        return;
    case AddressRegion::SteShadow:
    case AddressRegion::Cartridge:
    case AddressRegion::OpenBus:
        return;
    case AddressRegion::GenericPorts:
        logMmioWrite(addr, val);
        const_cast<std::vector<std::uint8_t>&>(ports_)[addr - kPortsBase] = val;
        return;
    case AddressRegion::VectorMirror:
    case AddressRegion::Rom:
    case AddressRegion::Void:
    case AddressRegion::BusError:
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
