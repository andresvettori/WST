#include <cstdlib>
#include "st_machine.h"

#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace wst {
extern long long g_wstBlitT;

namespace {

constexpr std::size_t kRamSize = 1024 * 1024;
constexpr moira::u32 kRomBase = 0xFC0000;
constexpr moira::u32 kSteRomBase = 0xE00000;
constexpr moira::u32 kPortsBase = 0xFF8000;
constexpr moira::u32 kPortsEnd = 0xFFFEFF;
constexpr moira::u32 kTtRamBase = 0x01000000;
constexpr unsigned kMaxMmioLogEntries = 32;

// TT030 register windows that are plain storage until each gets a model (Hatari ioMemTabTT.c)
bool isTtPort(moira::u32 a) {
    return (a >= 0xFF8262 && a <= 0xFF8263) || (a >= 0xFF8400 && a <= 0xFF85FF) || (a >= 0xFF8700 && a <= 0xFF871F) ||
           (a >= 0xFF8C00 && a <= 0xFF8C8F) ||
           (a >= 0xFF8E00 && a <= 0xFF8E0F) || (a >= 0xFFFA80 && a <= 0xFFFAAF);
}

} // namespace

StMachine::StMachine() : ram_(kRamSize), ports_(kPortsEnd - kPortsBase + 1) {
    mmuLatch_ = 0x05;
    setModel(moira::CPUModel::M68000);
}

void StMachine::setMachine(std::uint32_t romSize) {
    isSte_ = romSize >= 256 * 1024;
    romBase_ = isSte_ ? kSteRomBase : kRomBase;
}

void StMachine::setCpu(moira::CPUModel model) { setModel(model); iCache.timingOnly = dCache.timingOnly = true;   /* caches model the timing only (esp32ste): hits return memory's current content, no stale code */ cpu32_ = !(model == moira::CPUModel::M68000 || model == moira::CPUModel::M68010); updateAddressMask(); }

void StMachine::setTtRam(std::size_t bytes) { ttRam_.assign(bytes, 0); updateAddressMask(); }

// 32-bit bus only with a 68020+ and TT-RAM fitted; otherwise the ST 24-bit decoding (high byte ignored) stays.
void StMachine::updateAddressMask() { addrMask_ = (cpu32_ && !ttRam_.empty()) ? 0xFFFFFFFFu : 0xFFFFFFu; }

void StMachine::setCpuSpeed(double m) { cpuSpeed_ = m < 1.0 ? 1.0 : (m > 16.0 ? 16.0 : m); cpuSpeedFrac_ = 0.0; }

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
    isTt_ = rom_.size() >= 512 * 1024 && rom_[2] == 3;   // TOS 3.xx header version
    if (isTt_) { isSte_ = true; setCPModel(moira::CPModel::M68882); }   // the TT has a 68882 (TOS 3 executes FRESTORE at $E00080)
    return true;
}

void StMachine::reset() {
    if (rom_.size() < 8) {
        throw std::runtime_error("ROM is not loaded or is too small");
    }

    mfp_.reset();
    mfp2_.setBase(0xFFFA81);
    mfp2_.reset();
    for (unsigned l = 0; l < 8; ++l) mfp2_.setGPIPLine(l, true);   // TT-MFP inputs idle high (esp32ste tt_mfp.c)
    nvram_.reset();
    scc_.reset();
    ncr_.reset();
    shifter_.reset();
    shifter_.setSte(isSte_);
    acia_.reset();
    dmaFdc_.reset();
    ide_.reset();
    dmaFdc_.setMemory(ram_.data(), ram_.size());
    dmaFdc_.setDmaWriteHook([this](std::uint32_t a, std::uint32_t n) {   // the 68030 does not snoop DMA: stale ST-RAM lines would run old code (HDDRIVER loader at 32 MHz)
        if (!cpu32_) return;
        for (std::uint32_t o = 0; o < n; o += 4) { iCache.invalidate(a + o); dCache.invalidate(a + o); }
    });
    steAudio_.reset();
    ym2149_.reset();
    blitter_.reset();
    glueCycleAccumulator_ = 0;
    glueLine_ = 0;
    bottomOpen_ = topOpen_ = false;
    hblPending_ = vblPending_ = false;
    totalCycles_ = 0;
    pendingWait_ = 0;
    vectorCounts_.fill(0);
    hblCount_ = vblCount_ = 0;
    mmuLatch_ = ram_.size() == 512 * 1024 ? 0x04 :
                 ram_.size() == 1024 * 1024 ? 0x05 :
                 ram_.size() == 2 * 1024 * 1024 ? 0x08 :
                 ram_.size() == 2560 * 1024 ? 0x09 :
                 ram_.size() == 4 * 1024 * 1024 ? 0x0A : 0;
    std::fill(ram_.begin(), ram_.end(), 0);
    std::fill(ports_.begin(), ports_.end(), 0);
    ttShown_ = false;
    if (isTt_) ports_[0xFF8E09 - kPortsBase] = 0x01;   // SCU general register 1: TOS 3 expects 1 (Hatari scu_vme.c)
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
    address = maskAddr(address);
    if (address >= kTtRamBase && address - kTtRamBase < ttRam_.size()) return AddressRegion::TtRam;
    if (address < 8) return AddressRegion::VectorMirror;
    if (address < 0x400000) return AddressRegion::Ram;
    if (address >= romBase_ && address - romBase_ < rom_.size()) return AddressRegion::Rom;

    if (mfp_.handles(address)) return AddressRegion::Mfp;
    if (isTt_ && mfp2_.handles(address)) return AddressRegion::Mfp2;
    if (isTt_ && nvram_.handles(address)) return AddressRegion::Nvram;
    if (isTt_ && scc_.handles(address)) return AddressRegion::Scc;
    if (isTt_ && ncr_.handles(address)) return AddressRegion::Ncr;
    if (acia_.handles(address)) return AddressRegion::Acia;
    if (dmaFdc_.handles(address)) return AddressRegion::DmaFdc;
    if (ide_.handles(address)) return AddressRegion::Ide;
    if (isSte_ && steAudio_.handles(address)) return AddressRegion::SteAudio;
    if (isSte_ && blitter_.handles(address)) return AddressRegion::Blitter;
    if (ym2149_.handles(address)) return AddressRegion::Ym2149;
    if (isTt_ && (address == 0xFF8262 || address == 0xFF8263)) return AddressRegion::GenericPorts;   // TT shift mode (the ST shifter window ends at $FF8265)
    if (shifter_.handlesRead(address)) return AddressRegion::Shifter;

    // I/O map per machine model, as Hatari and esp32ste have it: absent hardware raises a bus error
    // (EmuTOS detects blitter/Mega STE/TT/FPU through it); a few unused windows read $FF.
    if (isTt_ && isTtPort(address)) return AddressRegion::GenericPorts;
    if (isSte_ && address >= kRomBase && address < 0xFF0000) return AddressRegion::OpenBus;
    if (address >= 0xFA0000 && address < kRomBase) return AddressRegion::Cartridge;
    if (address >= 0xFF8000 && address <= 0xFF800F) return AddressRegion::OpenBus;     // MMU block
    if (address >= 0xFF9000 && address <= 0xFF9001) return AddressRegion::OpenBus;
    if (isSte_ && ((address >= 0xFF9200 && address <= 0xFF9203) ||                      // STE joypad ports
                   (address >= 0xFF9210 && address <= 0xFF9217)))
        return AddressRegion::SteShadow;
    if (address >= 0xFFFC08 && address <= 0xFFFDFF) return AddressRegion::OpenBus;      // no RTC: reads $FF
    if (address >= kPortsBase) return AddressRegion::BusError;
    if (address >= 0x400000) return AddressRegion::Void;
    return AddressRegion::BusError;
}

int StMachine::busWaitCycles(moira::u32 address, moira::u32 size) const {
    address = maskAddr(address);
    if (address >= 0xFF8000 && address <= 0xFF800F) return size <= 2 ? 4 : 8;   // MMU block
    switch (classifyAddress(address)) {
    case AddressRegion::Ram:
        return address < ram_.size() ? 0 : 0;
    case AddressRegion::TtRam:
        return 0;
    case AddressRegion::Rom:
        return 0;
    case AddressRegion::Mfp:
    case AddressRegion::Mfp2:
    case AddressRegion::Scc:
    case AddressRegion::Nvram:
    case AddressRegion::Ncr:
    case AddressRegion::Acia:
    case AddressRegion::Ide:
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

bool StMachine::deActive() const {
    return glueLine_ >= firstDeLine() && glueLine_ <= lastDeLine() &&
           glueCycleAccumulator_ >= kDeStartCycle && glueCycleAccumulator_ < kDeEndCycle;
}

// The line has a display at all (the shifter works out from the cycle where the video counter is).
bool StMachine::lineHasDisplay() const { return glueLine_ >= firstDeLine() && glueLine_ <= lastDeLine(); }

// Where the display of the current line starts as far as the writes so far tell (the counter a CPU read sees moves from there).
unsigned StMachine::estDeStart() const {
    if (detectLeftOpen() || detectLeftOpenByRes()) return 4;
    unsigned s = is60At(52) ? 52 : 56;
    if (wideLeftAtLineStart_) s -= shifter_.resolution() == AtariShifter::Low ? 16 : 8;
    return s;
}

void StMachine::updateIpl() {
    // TT / Mega STE: the SCU masks the motherboard interrupts (Hatari scu_vme.c): system mask $FF8E01 (bit 4 VBL, bit 2 HBL, bit 1 software
    // interrupt from $FF8E05) and VME mask $FF8E0D (bit 6 MFP / TT-MFP, bit 5 SCC). Both reset to 0; TOS sets $14 and $60.
    const bool scu = isTt_;
    const std::uint8_t sysMask = scu ? ports_[0xFF8E01 - kPortsBase] : 0xFF, vmeMask = scu ? ports_[0xFF8E0D - kPortsBase] : 0xFF;
    const bool soft = scu && (ports_[0xFF8E05 - kPortsBase] & 1) && (sysMask & 2);
    if ((mfp_.interruptPending() || (isTt_ && mfp2_.interruptPending())) && (vmeMask & 0x40)) setIPL(6);   // the TT-MFP shares level 6 (esp32ste st.c)
    else if (isTt_ && scc_.irq() && (vmeMask & 0x20)) setIPL(5);   // SCC: level 5, vectored, gated by the VME mask (Hatari scu_vme.c)
    else if (vblPending_ && (sysMask & 0x10)) setIPL(4);
    else if (nf_ && nf_->irqPending()) setIPL(NatFeats::kIntLevel);   // NatFeats Ethernet: level 3, autovector, level sensitive until acknowledged
    else if (hblPending_ && (sysMask & 0x04)) setIPL(2);
    else if (soft) setIPL(1);
    else setIPL(0);
}

namespace {
// 68000 "pairing" (Hatari M68000_AddCyclesWithPairing): an instruction ending in an odd 2-cycle internal step followed
// by one starting with such a step share one bus slot, so the pair costs 4 less than the sum of the rounded costs.
enum Fam { F_OTHER, F_EXG, F_DBCC, F_MOVE, F_MOVEA, F_CMPA, F_CMP, F_BCC, F_BTST, F_MULU, F_MULS, F_DIVU, F_DIVS,
           F_JSR, F_ADD, F_SUB, F_ABCD, F_SBCD, F_SHIFT, F_LEA, F_JMP, F_OR, F_AND, F_EOR, F_NOT, F_CLR, F_NEG,
           F_ADDX, F_SUBX, F_COUNT };

Fam opFamily(unsigned op) {
    switch (op >> 12) {
    case 0x0: return ((op & 0xF1C0) == 0x0100 || (op & 0xFFC0) == 0x0800) ? F_BTST : F_OTHER;
    case 0x1: case 0x2: case 0x3: return ((op >> 6) & 7) == 1 ? F_MOVEA : F_MOVE;
    case 0x4:
        if ((op & 0xF1C0) == 0x41C0) return F_LEA;
        if ((op & 0xFFC0) == 0x4EC0) return F_JMP;
        if ((op & 0xFFC0) == 0x4E80) return F_JSR;
        if ((op & 0xC0) != 0xC0) {
            if ((op & 0xFF00) == 0x4200) return F_CLR;
            if ((op & 0xFF00) == 0x4400) return F_NEG;
            if ((op & 0xFF00) == 0x4600) return F_NOT;
        }
        return F_OTHER;
    case 0x5: return (op & 0xF0F8) == 0x50C8 ? F_DBCC : F_OTHER;
    case 0x6: return ((op >> 8) & 15) >= 2 ? F_BCC : F_OTHER;
    case 0x8:
        if ((op & 0xF1C0) == 0x80C0) return F_DIVU;
        if ((op & 0xF1C0) == 0x81C0) return F_DIVS;
        if ((op & 0xF1F0) == 0x8100) return F_SBCD;
        return F_OR;
    case 0x9: case 0xD: {
        const bool sub = (op >> 12) == 9;
        const unsigned opm = (op >> 6) & 7;
        if (opm == 3 || opm == 7) return F_OTHER;                       // SUBA/ADDA
        if (opm >= 4 && (op & 0x30) == 0) return sub ? F_SUBX : F_ADDX;
        return sub ? F_SUB : F_ADD;
    }
    case 0xB: {
        const unsigned opm = (op >> 6) & 7;
        if (opm == 3 || opm == 7) return F_CMPA;
        return opm < 3 ? F_CMP : F_EOR;
    }
    case 0xC:
        if ((op & 0xF1C0) == 0xC0C0) return F_MULU;
        if ((op & 0xF1C0) == 0xC1C0) return F_MULS;
        if ((op & 0xF1F8) == 0xC140 || (op & 0xF1F8) == 0xC148 || (op & 0xF1F8) == 0xC188) return F_EXG;
        if ((op & 0xF1F0) == 0xC100) return F_ABCD;
        return F_AND;
    case 0xE: return F_SHIFT;
    default: return F_OTHER;
    }
}

struct PairTable {
    bool t[F_COUNT][F_COUNT] = {};
    PairTable() {
        auto set = [&](Fam a, std::initializer_list<Fam> bs) { for (Fam b : bs) t[a][b] = true; };
        set(F_EXG, {F_DBCC, F_MOVE, F_MOVEA});
        set(F_CMPA, {F_BCC}); set(F_CMP, {F_BCC}); set(F_BTST, {F_BCC});
        set(F_MULU, {F_MOVEA, F_MOVE, F_DIVU, F_DIVS, F_JSR}); set(F_MULS, {F_MOVEA, F_MOVE, F_DIVU, F_DIVS, F_JSR});
        set(F_ADD, {F_MOVE}); set(F_SUB, {F_MOVE});
        set(F_ABCD, {F_DBCC}); set(F_SBCD, {F_DBCC});
        set(F_SHIFT, {F_DBCC, F_MOVE, F_MOVEA, F_LEA, F_JMP, F_ADD, F_SUB, F_OR, F_AND, F_EOR, F_NOT, F_CLR, F_NEG,
                      F_ADDX, F_SUBX, F_ABCD, F_SBCD});
    }
};
const PairTable kPair;
}  // namespace

void StMachine::enableNatFeats(std::unique_ptr<NetBackend> net) {
    NfMemory mem;
    mem.rd8 = [this](std::uint32_t a) { return static_cast<std::uint8_t>(read8(a)); };
    mem.wr8 = [this](std::uint32_t a, std::uint8_t v) { write8(a, v); };
    nf_ = std::make_unique<NatFeats>(std::move(mem));
    if (net) nf_->setNetwork(std::move(net));
}

// Runs a NatFeats call on the host and steps over the opcode: the guest stub is `dc.w $730x ; rts`.
bool StMachine::handleNatFeat(unsigned op) {
    const std::uint32_t sp = getSP();
    static const bool trace = std::getenv("WST_NFTRACE") != nullptr;
    if (trace) std::fprintf(stderr, "NF op %04X pc=%08X sp=%08X sr=%04X ret=%08X\n", op, (unsigned)getPC(), (unsigned)sp, (unsigned)getSR(), (unsigned)read32(sp));
    setD(0, op == 0x7300 ? nf_->nfId(sp) : nf_->nfCall(sp));
    reg.pc += 2; queue.ird = queue.irc; queue.irc = read16(reg.pc);    // same effect as Moira's prefetch(): the rts is next
    updateIpl();                                                        // an acknowledge may have released the interrupt
    return true;
}

std::uint64_t StMachine::executeInstructions(std::uint64_t count) {
    std::uint64_t executed = 0;
    for (; executed < count; ++executed) {
        if (pcHook_ && ((getPC() & 0xFFFFFF) - hookLo_) < hookLen_ && pcHook_(*this)) continue;   // host-handled instruction
        if (nf_ && (getIRD() == 0x7300 || getIRD() == 0x7301) && handleNatFeat(getIRD())) continue;   // NatFeats (illegal on a real machine)
        const auto clockBefore = getClock();
        pendingWait_ = 0; instrStart_ = clockBefore;
        const Fam curFam = opFamily(getIRD());
        // LEA (d8,An,Xn) and (d8,PC,Xn) take 14 cycles on the ST (12 on a bare 68000: unaligned prefetch in this mode), rounded to 16 below (Hatari gencpu LEA note; measured in SPOON).
        const unsigned leaIrd = getIRD();
        const bool leaIndexed = (leaIrd & 0xF1C0) == 0x41C0 && (((leaIrd >> 3) & 7) == 6 || (leaIrd & 0x3F) == 0x3B);
        execute();
        if (leaIndexed && !aseBus_) pendingWait_ += 2;
        // ST bus cycles are 4-cycle aligned: every instruction costs a multiple of 4.
        auto elapsed = getClock() - clockBefore;
        if (elapsed < 0) elapsed = 0;
        std::uint64_t cpuCycles = static_cast<std::uint64_t>(elapsed) + pendingWait_;
        {   // diagnostics: WST_CPU_SCALE=0.9 runs the 68000 that much faster (to test timing hypotheses)
            static const double scale = std::getenv("WST_CPU_SCALE") ? std::atof(std::getenv("WST_CPU_SCALE")) : 1.0;
            if (scale != 1.0) cpuCycles = static_cast<std::uint64_t>(double(cpuCycles) * scale);
        }
        {   // pairing (see kPair): the odd 2-cycle tail of the previous instruction is shared with this one
            const long long raw = static_cast<long long>(cpuCycles - pendingWait_);
            const bool pair = kPair.t[lastPairFam_][curFam] && (lastPairCycles_ & 3) == 2 && (raw & 3) == 2;
            lastPairFam_ = curFam; lastPairCycles_ = raw;
            static const bool noPair = std::getenv("WST_NOPAIR") != nullptr;   // diagnostics
            if (pair && !noPair && !aseBus_) cpuCycles -= 2;
        }
        if (!aseBus_) cpuCycles = (cpuCycles + 3) & ~std::uint64_t(3);
        if (cpuSpeed_ != 1.0) {   // faster clock: the same instruction takes fewer 8 MHz-based cycles (fractions carried over)
            const double exact = double(cpuCycles) / cpuSpeed_ + cpuSpeedFrac_;
            cpuCycles = static_cast<std::uint64_t>(exact);
            cpuSpeedFrac_ = exact - double(cpuCycles);
        }
        if (isSte_) {
            cpuCycles += blitDebt_; blitDebt_ = 0;
            cpuCycles += blitter_.cpuTime(static_cast<unsigned>(elapsed));   // (the blit's own wait is not a 68000 access)
            mfp_.setGPIPLine(3, !blitter_.busy());   // blitter done line: low while it runs
        }
        setClock(clockBefore + static_cast<moira::i64>(cpuCycles));
        totalCycles_ += cpuCycles;
        mfp_.tick(cpuCycles);
        if (nf_ && totalCycles_ - nfPoll_ >= 20000) { nfPoll_ = totalCycles_; nf_->tick(); updateIpl(); }   // incoming network frames
        if (isTt_) { mfp2_.tick(cpuCycles); scc_.tick(cpuCycles); }
        acia_.tick(cpuCycles);
        dmaFdc_.tick(cpuCycles);
        ide_.tick(cpuCycles);
        ym2149_.tick(cpuCycles);
        mfp_.setGPIPLine(5, !(dmaFdc_.irq() || ide_.irq()));   // FDC/HDC INTRQ is active-low on GPIP5
        steAudio_.setTt(isTt_);
        const bool frameEnded = steAudio_.tick(cpuCycles, ram_.data(), ram_.size());
        if (frameEnded && isSte_) mfp_.timerEvent(0);   // DMA frame end -> Timer A input
        if (isSte_) {
            // STE: GPIP 7 = monochrome-detect (1 = colour) XOR "DMA sound playing"; EmuTOS/TOS undo the XOR when they
            // read the monitor. In repeat mode the line pulses back at each frame's end (as Timer A's input does).
            const bool play = steAudio_.playing();
            if (frameEnded && play) mfp_.setGPIPLine(7, !mono_);
            mfp_.setGPIPLine(7, mono_ ? play : !play);
        }
        mfp_.setGPIPLine(4, !acia_.irq());   // ACIA /IRQ is active-low on GPIP4
        advanceGlueCycles(cpuCycles);
        updateIpl();
    }
    return executed;
}

// Frequency (bit 1 clear = 60 Hz) in force at `cycle` of the current line, from the writes stamped up to then.
bool StMachine::is60At(unsigned cycle) const {
    std::uint8_t sync = syncAtLineStart_;
    for (const auto& e : lineSync_) { if (e.first <= cycle) sync = e.second; else break; }
    return (sync & 2) == 0;
}

// Left border removal: a brief 60 Hz pulse (and back to 50 Hz) before the 50 Hz display start (cycle 56). A sustained 60 Hz is a plain 60 Hz line.
bool StMachine::detectLeftOpen() const {
    bool saw60 = false, backTo50 = false;
    std::uint8_t sync = syncAtLineStart_;
    for (const auto& e : lineSync_) {
        if (e.first >= kDeStartCycle) break;
        if ((sync & 2) && !(e.second & 2)) saw60 = true;
        else if ((e.second & 2) && saw60) backTo50 = true;
        sync = e.second;
    }
    return saw60 && backTo50;
}

void StMachine::renderDisplayLine() {
    static const unsigned long long dbgFrom = std::getenv("WST_DEDBG") ? std::strtoull(std::getenv("WST_DEDBG"), nullptr, 10) : 0;
    if (std::getenv("WST_DEDBG") && vblCount_ >= dbgFrom && vblCount_ < dbgFrom + 1) { std::fprintf(stderr, "DE line %u start %u stop %u res0=%u sync0=%u ev:", glueLine_, lineDeStart_, lineDeStop_, (unsigned)resAtLineStart_, (unsigned)syncAtLineStart_); for (auto& e : lineSync_) std::fprintf(stderr, " S%u=%u", e.first, (unsigned)e.second); for (auto& e : lineRes_) std::fprintf(stderr, " R%u=%u", e.first, (unsigned)e.second); std::fprintf(stderr, "\n"); }
    shifter_.renderLine(ram_.data(), ram_.size(), glueLine_ - firstDeLine(), lineDeStart_, lineDeStop_);
}

void StMachine::advanceGlueCycles(std::uint64_t cycles) {
    // Walk the line in segments so every GLUE event lands on its exact cycle: line length latch (56), DE start (56), the DE window
    // decision (376), the end of a line whose right border is open, Timer B's input (display stop + 24), and the line end (512 / 508).
    while (cycles > 0) {
        const bool inDeLine = glueLine_ >= firstDeLine() && glueLine_ <= lastDeLine();
        const std::uint64_t acc = glueCycleAccumulator_;
        std::uint64_t next = lineLen_;
        auto consider = [&](std::uint64_t c) { if (c > acc && c < next) next = c; };
        consider(kDeStartCycle);                                   // latch of the line length; DE start of a normal line
        const unsigned restartLine = isTt_ ? linesPerFrame() - 3 : (shifter_.syncReg() & 2) ? 310 : 260, restartPos = isSte_ ? 60 : 56;
        if (glueLine_ == restartLine) consider(restartPos);
        if (inDeLine) {
            consider(kDeEndCycle);
            if (rightOpenPending_) consider(lineDeStop_);
            if (timerBPending_) consider(timerBAt_);
        }
        const std::uint64_t step = std::min<std::uint64_t>(cycles, next - acc);
        glueCycleAccumulator_ += step;
        cycles -= step;
        const std::uint64_t now = glueCycleAccumulator_;
        if (glueLine_ == restartLine && now == restartPos) shifter_.restartCounter();   // the video counter reloads from the base registers here (Hatari RestartVideoCounter)
        if (now == kDeStartCycle) {
            lineLen_ = lineLatched60() ? 508 : 512;                // the GLUE looks at the frequency once per line, here
            if (inDeLine) mfp_.setTimerInput(1, true);
        }
        if (inDeLine && now == kDeEndCycle) {
            // The display window is decided from the sync / resolution writes up to here.
            lineDeStart_ = 56; lineDeStop_ = 376; rightOpenPending_ = false;
            int lineShiftNow = 0;
            if (shifter_.resolution() != AtariShifter::High) {
                lineDeStart_ = (detectLeftOpen() || detectLeftOpenByRes()) ? 4 : (is60At(52) ? 52 : 56);
                lineDeStop_ = is60At(372) ? 372 : (is60At(376) ? 464 : 376);
                if (wideLeftAtLineStart_ && lineDeStart_ != 4) lineDeStart_ -= shifter_.resolution() == AtariShifter::Low ? 16 : 8;
                const unsigned stop = stopMiddleCycle();           // a switch to high resolution while the display is on stops it there
                if (stop && stop < lineDeStop_) lineDeStop_ = stop;
                lineShiftNow = stabiliserShift();
                if (hiLeftOpenThis_) lineDeStart_ = 4;             // Hatari: the line after a right border opened by high resolution starts at 4
                if (!stop && rightOpenByHi()) { lineDeStop_ = 508; hiLeftOpenNext_ = true; }   // Hatari RIGHT_OFF_FULL: high resolution after cycle 164 removes the right border (226 bytes)
            }
            if (blankThis_ || blankEarlyHi()) { lineDeStart_ = lineDeStop_ = 56; lineShiftNow = 0; }
            shifter_.setLineShift(lineShiftNow);
            timerBPending_ = true;
            // Hatari: the DE end of a right border opened by a 60 Hz write at 376 is 512 + HSync_On_Offset_Low (460 STE, 462 STF); Timer B follows that DE end,
            // while the bytes fetched per line (renderLine, from the 464 fetch stop) are fixed (26 + 160 + 44).
            timerBAt_ = (lineDeStop_ == 464 ? (isSte_ ? 460u : 462u) : lineDeStop_) + kTimerBDelay;
            if (blankThis_) timerBPending_ = false;
            if (lineDeStop_ > kDeEndCycle) rightOpenPending_ = true;   // the line keeps being fetched until its stop
            else renderDisplayLine();
        } else if (inDeLine && rightOpenPending_ && now == lineDeStop_) {
            rightOpenPending_ = false;
            renderDisplayLine();
        }
        if (inDeLine && timerBPending_ && now == timerBAt_) {
            timerBPending_ = false;
            mfp_.setTimerInput(1, false);
            mfp_.timerEvent(1);                                    // Timer B event count: end of each displayed line
        }
        if (now == lineLen_) {
            glueCycleAccumulator_ = 0;
            rightOpenPending_ = timerBPending_ = false;
            lineSync_.clear(); syncAtLineStart_ = shifter_.syncReg();
            applyLineEndTricks();
            blankThis_ = blankNextLine();
            hiLeftOpenThis_ = hiLeftOpenNext_; hiLeftOpenNext_ = false;
            lineRes_.clear(); resAtLineStart_ = shifter_.modeReg();
            wideLeftAtLineStart_ = wideLeftNext_;
            lineLen_ = 512;
            shifter_.startLine();
            hblPending_ = true;
            if (isSte_) blitDebt_ += blitter_.lineEnd();
            ++hblCount_;
            if (++glueLine_ >= linesPerFrame()) {
                glueLine_ = 0;
                bottomOpen_ = topOpen_ = false;
                shifter_.endFrame();
                if (isTt_) renderTtFrame();
                shifter_.beginFrame();
                vblPending_ = true;
                ++vblCount_; acia_.ikbd().tickFrame();
                if (vblCount_ == 150 && !ttRam_.empty() && addrMask_ == 0xFFFFFFFFu && ram_.size() > 0x5AC && ram_[0x5A4] == 0 && ram_[0x5A5] == 0 && ram_[0x5A6] == 0 && ram_[0x5A7] == 0) {
                    // Accelerator boot code does this for a ST TOS (which clears $5A4 in its init): publish the FastRAM (ramtop + ramvalid) for HDDRIVER, MagiC, MiNT
                    const moira::u32 top = kTtRamBase + static_cast<moira::u32>(ttRam_.size());
                    for (int i = 0; i < 4; ++i) { ram_[0x5A4 + i] = static_cast<std::uint8_t>(top >> (24 - 8 * i)); ram_[0x5A8 + i] = static_cast<std::uint8_t>(0x1357BD13u >> (24 - 8 * i)); }
                }
            }
        }
    }
}

// The GLUE latches the line length (508 at 60 Hz, 512 at 50 Hz) early in the line: a switch to 60 Hz after the latch only counts from the next line.
bool StMachine::lineLatched60() const {
    const unsigned setPal = isSte_ ? 56 : 54;
    std::uint8_t sync = syncAtLineStart_;
    for (const auto& e : lineSync_) {
        if (e.first > setPal) break;
        if (e.first == setPal && !(e.second & 2)) continue;
        sync = e.second;
    }
    return (sync & 2) == 0;
}

// Left border removal by resolution (the classic hi-res pulse): high resolution written at the very end of the previous line and left
// again a few cycles into this one (after the display could start at 4, before the stabiliser window closes at ~40).
bool StMachine::detectLeftOpenByRes() const {
    if (resAtLineStart_ != 2) return false;
    for (const auto& e : lineRes_) {
        if (e.second == 2) continue;
        return e.first > 4 && e.first <= 40;
    }
    return false;
}

// First switch to high resolution while the display is on: the display stops there (rounded up to the 4-cycle grid), 0 = none.
// A switch to high resolution between 50 and 10 cycles before the line end (Hatari "sync high"): the NEXT line is empty - no data, no counter advance.
bool StMachine::blankNextLine() const {
    for (const auto& e : lineRes_) {
        if (e.second != 2) continue;
        return e.first >= lineLen_ - 50 && e.first <= lineLen_ - 10;
    }
    return false;
}

// Hatari "stabiliser": left border by high resolution, then medium and low again: the picture is shifted by 0/13/9/5/1 pixels depending on when low returns.
int StMachine::stabiliserShift() const {
    if (resAtLineStart_ != 2) return 0;
    bool med = false;
    for (const auto& e : lineRes_) {
        if (e.second == 2) continue;
        if (e.second == 1 && !med) { med = true; continue; }
        if (e.second != 0 || !med) return 0;
        switch (e.first) { case 16: return 0; case 20: return 13; case 24: return 9; case 28: return 5; case 32: return 1; default: return 0; }
    }
    return 0;
}

// Hatari: high resolution written early in the line (cycles 5..56) without low resolution returning in time makes the line empty
// (no data, no counter advance): the return must come by 28 when the hi write was by 28, by 56 otherwise.
bool StMachine::blankEarlyHi() const {
    for (std::size_t i = 0; i < lineRes_.size(); ++i) {
        const auto& e = lineRes_[i];
        if (e.second != 2 || e.first <= 4 || e.first > 56) continue;
        const unsigned limit = e.first <= 28 ? 28 : 56;
        for (std::size_t j = i + 1; j < lineRes_.size(); ++j) if (lineRes_[j].second != 2 && lineRes_[j].first <= limit) return false;
        return true;
    }
    return false;
}

// Hatari: shifter stop/restart (res 3 for 8..32 cycles after cycle 64) and the medium/low toggle at cycle 84 scroll the picture on all following lines.
void StMachine::applyLineEndTricks() {
    for (std::size_t i = 0; i < lineRes_.size(); ++i) {
        const auto& e = lineRes_[i];
        if (e.second == 3 && e.first >= 64 && i + 1 < lineRes_.size() && lineRes_[i + 1].second != 3) {
            const unsigned c2 = lineRes_[i + 1].first;
            if (c2 >= 72 && c2 - e.first <= 32) {
                const unsigned d = (((c2 + 3) & ~3u) - ((e.first + 3) & ~3u)) % 16;
                const int shift = d == 4 ? -12 : d == 8 ? -8 : d == 12 ? -4 : 0;
                shifter_.setFrameShift(shift); shifter_.adjustCounter(d == 4 ? -6 : d == 8 ? -4 : d == 12 ? -2 : 0);
            }
        } else if (e.second == 1 && e.first == 84 && i + 1 < lineRes_.size() && lineRes_[i + 1].second == 0) {
            switch (lineRes_[i + 1].first) {
            case 100: shifter_.setFrameShift(13); break;
            case 104: shifter_.setFrameShift(9); shifter_.adjustCounter(-2); break;
            case 92: shifter_.setFrameShift(5); shifter_.adjustCounter(-4); break;
            case 96: shifter_.setFrameShift(1); shifter_.adjustCounter(-6); break;
            default: break;
            }
        }
    }
}

// Hatari: the first switch to high resolution between cycle 165 and the display end removes the right border and the next line gets the left one.
bool StMachine::rightOpenByHi() const {
    for (const auto& e : lineRes_)
        if (e.second == 2 && e.first > 164 && e.first <= 376) return true;
    return false;
}

// First switch to high resolution while the display is on (Hatari): up to cycle 164 it stops the display at 164 (unless low resolution
// comes back before then); after 164 it removes the right border instead. 0 = none.
unsigned StMachine::stopMiddleCycle() const {
    for (std::size_t i = 0; i < lineRes_.size(); ++i) {
        const auto& e = lineRes_[i];
        if (e.second != 2 || e.first <= lineDeStart_ || e.first >= lineDeStop_) continue;
        if (e.first > 164) return 0;
        for (std::size_t j = i + 1; j < lineRes_.size(); ++j) if (lineRes_[j].second != 2 && lineRes_[j].first <= 164) return 0;
        return 164;
    }
    return 0;
}

void StMachine::willInterrupt(moira::u8 level) {
    // IACK: GLUE latches are released by the CPU acknowledge; MFP is released in readIrqVector.
    if (std::getenv("WST_EXCDBG")) std::printf("IRQ level %u SR=%04X pc=%06X\n", (unsigned)level, (unsigned)getSR(), (unsigned)getPC() & 0xFFFFFF);
    if (level == 4) vblPending_ = false;
    else if (level == 2) hblPending_ = false;
    setIPL(0);
}

void StMachine::didJumpToVector(int nr, moira::u32 addr) {
    if (nr >= 0 && nr < 256) ++vectorCounts_[nr];
    if (nr == 2 && std::getenv("WST_BUSERR") && !ram_.empty()) {   // 68020+ bus-error frame: SR, PC, fmt/vector, ... fault address at +$10
        const moira::u32 sp = getSP();
        std::printf("BUSERR vbl=%llu SR=%04X PC=%08X fmt=%04X faultaddr=%08X ssw=%04X\n", (unsigned long long)vblCount_, read16(sp), read32(sp + 2), read16(sp + 6), read32(sp + 0x10), read16(sp + 0xA));
    }
    static unsigned printed = 0;
    if (nr < 24 && printed++ < 64) {
        std::printf("Exception vector %d -> $%06X PC=$%06X\n",
                    nr, static_cast<unsigned>(addr & 0xFFFFFF),
                    static_cast<unsigned>(getPC() & 0xFFFFFF));
        if (std::getenv("WST_EXCDBG")) {
            const unsigned sp = static_cast<unsigned>(getSP()) & 0xFFFFFF;
            std::printf("  pc0=%06X SP=%06X SR=%02X%02X stackedPC=%02X%02X%02X%02X\n", static_cast<unsigned>(getPC0()) & 0xFFFFFF, sp, ram_[sp], ram_[sp + 1], ram_[sp + 2], ram_[sp + 3], ram_[sp + 4], ram_[sp + 5]);
        }
    }
}

moira::IrqMode StMachine::readIrqVector(moira::u8 level, moira::u8 *vector) const {
    if (level == 6) {
        pendingWait_ += 8;   // the MFP puts its vector on the bus later than Moira's 4 IACK cycles: an MFP interrupt costs 56 cycles, not 44 (ASE, Hatari CPU_IACK_CYCLES_MFP)
        *vector = (isTt_ && !mfp_.interruptPending() && mfp2_.interruptPending()) ? const_cast<AtariMfp&>(mfp2_).acknowledgeVector() : const_cast<AtariMfp&>(mfp_).acknowledgeVector();
        if (*vector == 24) return moira::IrqMode::SPURIOUS;
        return moira::IrqMode::USER;
    }
    if (level == 5 && isTt_) {   // SCC: vectored interrupt acknowledge (the chip drives WR2 + status bits)
        const int v = const_cast<AtariScc&>(scc_).acknowledge();
        if (v < 0) return moira::IrqMode::SPURIOUS;
        *vector = static_cast<moira::u8>(v);
        return moira::IrqMode::USER;
    }
    return moira::IrqMode::AUTO;
}

moira::u8 StMachine::rd8(moira::u32 addr) const {
    addr = maskAddr(addr);
    if (addr >= 8 && addr < 0x800 && (getSR() & 0x2000) == 0 && !mmu.mmu030.walking) {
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
    case AddressRegion::TtRam:
        return ttRam_[addr - kTtRamBase];
    case AddressRegion::Rom:
        return rom_[addr - romBase_];
    case AddressRegion::Mfp:
        if (!aseBus_) pendingWait_ += 2;
        return mfp_.read(addr);
    case AddressRegion::Mfp2:
        return mfp2_.read(addr);
    case AddressRegion::Ncr: {
        const auto v = ncr_.read(addr);
        { static const bool tt = std::getenv("WST_TTTRACE") != nullptr; static int n = 0; static std::set<std::uint64_t> seen; if (tt && seen.insert((std::uint64_t(addr) << 40) ^ (std::uint64_t(v) << 32) ^ getPC()).second && n++ < 400) std::printf("NCR %06X -> %02X pc=%06X\n", (unsigned)addr, (unsigned)v, (unsigned)getPC()); }
        return v;
    }
    case AddressRegion::Scc:
        return scc_.read(addr);
    case AddressRegion::Nvram: {
        const auto v = nvram_.read(addr);
        { static const bool tt = std::getenv("WST_TTTRACE") != nullptr; if (tt) std::printf("NVR %06X -> %02X pc=%06X\n", (unsigned)addr, (unsigned)v, (unsigned)getPC()); }
        return v;
    }
    case AddressRegion::Acia:
        return acia_.read(addr);
    case AddressRegion::Ide:
        return ide_.read8(addr);
    case AddressRegion::DmaFdc:
        return dmaFdc_.read(addr);
    case AddressRegion::SteAudio:
        return steAudio_.read(addr);
    case AddressRegion::Ym2149:
        if (!aseBus_ && !(addr & 1)) pendingWait_ += 1;
        return ym2149_.read(addr);
    case AddressRegion::Shifter:
        if (addr >= 0xFF8205 && addr <= 0xFF8209)
            shifter_.setScanPosition(glueLine_ >= firstDeLine() ? std::min(glueLine_, lastDeLine() + 1) - firstDeLine() : 0, glueLineCycle(), lineHasDisplay(), estDeStart());
        if (addr >= 0xFF8205 && addr <= 0xFF8209) { static int pn = 0; if (std::getenv("WST_RDDBG") && pn++ < 400000) std::fprintf(stderr, "RD line=%u cyc=%u ds=%u %06X v=%02X de=%d acc=%llu off=%lld ctr=%06X pc=%06X\n", glueLine_, glueLineCycle(), estDeStart(), (unsigned)addr, (unsigned)shifter_.read(addr), (int)lineHasDisplay(), (unsigned long long)glueCycleAccumulator_, (long long)(const_cast<StMachine*>(this)->getClock() - instrStart_), (unsigned)shifter_.videoCounter(), (unsigned)getPC()); }
        return shifter_.read(addr);
    case AddressRegion::Blitter:
        return blitter_.read(addr);
    case AddressRegion::SteShadow:
        return stePads_.read(addr);
    case AddressRegion::GenericPorts:
        logMmioRead(addr);
        if (isTt_ && (addr == 0xFF8E03 || addr == 0xFF8E0F)) {   // SCU interrupt state (read only)
            const bool mfpP = mfp_.interruptPending() || mfp2_.interruptPending();
            if (addr == 0xFF8E0F) return std::uint8_t(((mfpP ? 0x40 : 0) & ports_[0xFF8E0D - kPortsBase]));
            // Raw pending bits, before the mask (Hatari scu_vme.c: "pending bits before they are masked").
            return std::uint8_t((vblPending_ ? 0x10 : 0) | (hblPending_ ? 0x04 : 0) | ((ports_[0xFF8E05 - kPortsBase] & 1) ? 2 : 0));
        }
        if (isTt_ && addr == 0xFF8E01) {   // reading the system mask resets all pending SCU requests (Hatari scu_vme.c)
            const bool had = vblPending_ || hblPending_;
            vblPending_ = hblPending_ = false;
            if (had) const_cast<StMachine*>(this)->updateIpl();
        }
        return ports_[addr - kPortsBase];
    case AddressRegion::Cartridge: {
        const moira::u32 off = addr - 0xFA0000;
        return off < cart_.size() ? cart_[off] : 0xFF;
    }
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
    alignBus(addr);
    if (maskAddr(addr) < 0xFF8000u) return static_cast<moira::u16>(rd8(addr) << 8 | rd8(addr + 1));
    // I/O page: a multi-byte access bus-errors only if every byte it touches does (a word read at $FFFA12 reaches the MFP on the odd byte); the dead byte reads $FF (Hatari IoMem semantics)
    moira::u8 b[2]; bool ok[2];
    for (int i = 0; i < 2; ++i) { try { b[i] = rd8(addr + i); ok[i] = true; } catch (const moira::BusError&) { b[i] = 0xFF; ok[i] = false; } }
    if (!ok[0] && !ok[1]) throw moira::BusError(addr);
    return static_cast<moira::u16>(b[0] << 8 | b[1]);
}

moira::u32 StMachine::read32(moira::u32 addr) const {
    return static_cast<moira::u32>(read16(addr)) << 16 | read16(addr + 2);
}

void StMachine::wr8(moira::u32 addr, moira::u8 val) const {
    addr = maskAddr(addr);
    { static const char* w = std::getenv("WST_WATCHW"); static const unsigned long wa = w ? std::strtoul(w, nullptr, 16) : 0; static unsigned n = 0; if (w && addr == wa && n < 400) { ++n; std::printf("WATCHW %06X <= %02X pc0=%06X vbl=%llu line=%u cyc=%llu\n", addr, val, static_cast<unsigned>(getPC0()) & 0xFFFFFF, (unsigned long long)vblCount_, glueLine_, (unsigned long long)glueLineCycle()); } }
    if (addr >= 8 && addr < 0x800 && (getSR() & 0x2000) == 0 && !mmu.mmu030.walking) {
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
    case AddressRegion::TtRam:
        const_cast<std::vector<std::uint8_t>&>(ttRam_)[addr - kTtRamBase] = val;
        return;
    case AddressRegion::Mfp:
        if (!aseBus_) pendingWait_ += 2;
        mfp_.write(addr, val);
        return;
    case AddressRegion::Mfp2:
        mfp2_.write(addr, val);
        return;
    case AddressRegion::Ncr:
        { static const bool tt = std::getenv("WST_TTTRACE") != nullptr; static int n = 0; if (tt && n++ < 400) std::printf("NCW %06X=%02X pc=%06X\n", (unsigned)addr, (unsigned)val, (unsigned)getPC()); }
        ncr_.write(addr, val);
        return;
    case AddressRegion::Scc:
        scc_.write(addr, val);
        return;
    case AddressRegion::Nvram:
        { static const bool tt = std::getenv("WST_TTTRACE") != nullptr; if (tt) std::printf("NVW %06X=%02X pc=%06X\n", (unsigned)addr, (unsigned)val, (unsigned)getPC()); }
        nvram_.write(addr, val);
        return;
    case AddressRegion::Acia:
        acia_.write(addr, val);
        return;
    case AddressRegion::Ide:
        ide_.write8(addr, val);
        return;
    case AddressRegion::DmaFdc:
        dmaFdc_.write(addr, val);
        return;
    case AddressRegion::SteAudio:
        { static const bool tr = std::getenv("WST_SNDTRACE") != nullptr; static int n = 0; if (tr && n < 400 && addr != 0xFF8923 && addr != 0xFF8922) { ++n; std::fprintf(stderr, "SW %06X=%02X pc=%06X vbl=%llu\n", (unsigned)addr, (unsigned)val, (unsigned)getPC(), (unsigned long long)vblCount()); } }
        steAudio_.write(addr, val);
        return;
    case AddressRegion::Ym2149:
        if (!aseBus_ && !(addr & 1)) pendingWait_ += wordAccess_ ? 2 : 1;   // YM2149: a byte access (movep) 1 wait state, a word access 2 (it lands off the 4-cycle slot in indexed modes); the instruction then rounds to whole bus slots (esp32ste / Hatari loops: SPOON)
        ym2149_.write(addr, val);
        dmaFdc_.setDriveSelect(ym2149_.portA());
        return;
    case AddressRegion::Shifter:
        static const unsigned kStampOfs = std::getenv("WST_STAMP") ? unsigned(std::atoi(std::getenv("WST_STAMP"))) : 0;   // cycle offset of the sync/resolution write stamps (Hatari stamps them 2 cycles later)
        if (addr >= 0xFF8201 && addr <= 0xFF820D && std::getenv("WST_BLITSEQ")) std::fprintf(stderr, "VW %06X %02X t %lld\n", static_cast<unsigned>(addr), static_cast<unsigned>(val), static_cast<long long>(glueLine_) * kCyclesPerLine + glueCycleAccumulator_ + (const_cast<StMachine*>(this)->getClock() - instrStart_));
        shifter_.setBeamCycle(blitBeam_ >= 0 ? static_cast<unsigned>(blitBeam_) : static_cast<unsigned>(glueCycleAccumulator_ + (const_cast<StMachine*>(this)->getClock() - instrStart_)));
        if (addr >= 0xFF8205 && addr <= 0xFF8209) const_cast<AtariShifter&>(shifter_).setScanPosition(glueLine_ >= firstDeLine() ? std::min(glueLine_, lastDeLine() + 1) - firstDeLine() : 0, glueLineCycle(), lineHasDisplay(), estDeStart());
        { const unsigned wc = blitBeam_ >= 0 ? static_cast<unsigned>(blitBeam_) : static_cast<unsigned>(glueCycleAccumulator_ + (const_cast<StMachine*>(this)->getClock() - instrStart_) + kStampOfs);
          if (addr == 0xFF8260) lineRes_.emplace_back(wc, static_cast<std::uint8_t>(val & 3));
          // STE 16 extra pixels on the left (ASE OnHScrollWrite): $FF8264 = 0 within 40 cycles of a non-zero $FF8265
          const long long nowClk = const_cast<StMachine*>(this)->getClock();
          if (addr == 0xFF8265) { last8265_ = val & 15; last8265Clock_ = nowClk; wideLeftNext_ = false; }
          else if (addr == 0xFF8264) wideLeftNext_ = (val & 15) == 0 && last8265_ != 0 && nowClk - last8265Clock_ <= 40; }
        if (addr == 0xFF820A) lineSync_.emplace_back(blitBeam_ >= 0 ? static_cast<unsigned>(blitBeam_) : static_cast<unsigned>(glueCycleAccumulator_ + (const_cast<StMachine*>(this)->getClock() - instrStart_) + kStampOfs), static_cast<std::uint8_t>(val & 3));
        // Bottom-border overscan (ASE VideoTiming.OnSyncWrite): a 60 Hz pulse around the 50 Hz stop line (263) makes the display miss its stop.
        if ((addr == 0xFF8260 || addr == 0xFF820A) && std::getenv("WST_SYNCTRACE")) std::fprintf(stderr, "SY%s %02X line %u cyc %llu pc=%06X vbl=%llu\n", addr == 0xFF8260 ? "R" : "S", (unsigned)val, glueLine_, (unsigned long long)(glueCycleAccumulator_ + (const_cast<StMachine*>(this)->getClock() - instrStart_)), (unsigned)getPC(), (unsigned long long)vblCount_);
        if (addr == 0xFF820A && !(val & 2) && !topOpen_ && glueLine_ < kFirstDeLine && glueLine_ >= kFirstDeLineTopOpen - 2 && glueLine_ <= kFirstDeLineTopOpen + 1) topOpen_ = true;   // top border (ASE OnSyncWrite)
        if (addr == 0xFF820A && !(val & 2) && glueLine_ >= kLastDeLine - 1 && glueLine_ <= kLastDeLine + 1) bottomOpen_ = true;
        shifter_.write(addr, val);
        if (isTt_ && addr >= 0xFF8240 && addr <= 0xFF825F) {   // the ST palette is a window on the TT palette bank (STE bit order -> TT $0RGB)
            const unsigned i = (addr - 0xFF8240) >> 1, bank = ports_[0xFF8263 - kPortsBase] & 15;
            unsigned v = shifter_.palette(i), t = 0;
            for (int s = 0; s < 12; s += 4) { const unsigned g = (v >> s) & 15; t |= ((((g & 7) << 1) | (g >> 3))) << s; }
            auto& pp = const_cast<std::vector<std::uint8_t>&>(ports_);
            pp[0xFF8400 + 2 * (bank * 16 + i) - kPortsBase] = static_cast<std::uint8_t>(t >> 8);
            pp[0xFF8401 + 2 * (bank * 16 + i) - kPortsBase] = static_cast<std::uint8_t>(t);
        }
        return;
    case AddressRegion::Blitter: {
        BlitBus bus{const_cast<StMachine*>(this)};
        g_wstBlitT = static_cast<long long>(glueLine_) * kCyclesPerLine + glueCycleAccumulator_ + (const_cast<StMachine*>(this)->getClock() - instrStart_);
        pendingWait_ += blitter_.write(addr, val, bus);
        return;
    }
    case AddressRegion::SteShadow:
        stePads_.write(addr, val);
        return;
    case AddressRegion::Cartridge:
    case AddressRegion::OpenBus:
        return;
    case AddressRegion::GenericPorts:
        logMmioWrite(addr, val);
        { static const bool tt = std::getenv("WST_TTTRACE") != nullptr; if (tt && ((addr >= 0xFF8260 && addr <= 0xFF8265) || (addr >= 0xFF8E00 && addr < 0xFF8E10))) std::printf("TTW %06X=%02X pc=%06X vbl=%llu\n", (unsigned)addr, (unsigned)val, (unsigned)getPC(), (unsigned long long)vblCount_); }
        const_cast<std::vector<std::uint8_t>&>(ports_)[addr - kPortsBase] = val;
        if (isTt_ && addr == 0xFF8E01) vblPending_ = hblPending_ = false;   // writing the system mask also resets the pending requests
        if (isTt_ && addr >= 0xFF8E00 && addr <= 0xFF8E0F) const_cast<StMachine*>(this)->updateIpl();   // SCU mask / interrupter writes change the IPL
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
    if (isSte_ && blitter_.handles(maskAddr(addr)) && !(addr & 1)) {   // whole-word writes: control+skew land together
        BlitBus bus{const_cast<StMachine*>(this)};
        g_wstBlitT = static_cast<long long>(glueLine_) * kCyclesPerLine + glueCycleAccumulator_ + (const_cast<StMachine*>(this)->getClock() - instrStart_);
        pendingWait_ += blitter_.write16(maskAddr(addr), val, bus);
        return;
    }
    alignBus(addr);
    wordAccess_ = true;
    if (maskAddr(addr) < 0xFF8000u) {
        wr8(addr, static_cast<moira::u8>(val >> 8));
        wr8(addr + 1, static_cast<moira::u8>(val));
    } else {   // I/O page: see read16
        bool ok = false;
        try { wr8(addr, static_cast<moira::u8>(val >> 8)); ok = true; } catch (const moira::BusError&) {}
        try { wr8(addr + 1, static_cast<moira::u8>(val)); ok = true; } catch (const moira::BusError&) {}
        if (!ok) { wordAccess_ = false; throw moira::BusError(addr); }
    }
    wordAccess_ = false;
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
        std::printf("Unmapped %s $%06X PC=$%06X A0=%08X A1=%08X D0=%08X SP=%08X [%08X %08X %08X]\n",
                    write ? "write" : "read",
                    static_cast<unsigned>(maskAddr(addr)),
                    static_cast<unsigned>(getPC()), (unsigned)getA(0), (unsigned)getA(1), (unsigned)getD(0), (unsigned)getSP(),
                    (unsigned)(getSP() < ram_.size() - 12 ? (ram_[getSP()] << 24 | ram_[getSP()+1] << 16 | ram_[getSP()+2] << 8 | ram_[getSP()+3]) : 0),
                    (unsigned)(getSP() < ram_.size() - 12 ? (ram_[getSP()+4] << 24 | ram_[getSP()+5] << 16 | ram_[getSP()+6] << 8 | ram_[getSP()+7]) : 0),
                    (unsigned)(getSP() < ram_.size() - 12 ? (ram_[getSP()+8] << 24 | ram_[getSP()+9] << 16 | ram_[getSP()+10] << 8 | ram_[getSP()+11]) : 0));
    }
}

} // namespace wst

namespace wst {
extern long long g_wstBlitT;

std::size_t StMachine::drainAudio(std::int16_t* out, std::size_t maxFrames) {
    std::size_t n = std::min({maxFrames, ym2149_.available(), steAudio_.available()});
    if (n == 0) return 0;
    std::vector<std::int16_t> ym(n), ste(2 * n);
    ym2149_.drain(ym.data(), n);
    steAudio_.drain(ste.data(), n);
    for (std::size_t i = 0; i < n; ++i) {
        out[2 * i] = static_cast<std::int16_t>(std::clamp(int(ym[i]) + ste[2 * i], -32768, 32767));
        out[2 * i + 1] = static_cast<std::int16_t>(std::clamp(int(ym[i]) + ste[2 * i + 1], -32768, 32767));
    }
    return n;
}

} // namespace wst

namespace wst {
extern long long g_wstBlitT;

std::uint16_t StMachine::BlitBus::read16(std::uint32_t a) {
    ++acc;
    a &= 0xFFFFFE;
    if (a + 1 < m->ram_.size()) return static_cast<std::uint16_t>(m->ram_[a] << 8 | m->ram_[a + 1]);
    if (a >= m->romBase_ && a - m->romBase_ + 1 < m->rom_.size())
        return static_cast<std::uint16_t>(m->rom_[a - m->romBase_] << 8 | m->rom_[a - m->romBase_ + 1]);
    return 0xFFFF;
}

void StMachine::BlitBus::write16(std::uint32_t a, std::uint16_t v) {
    const unsigned when = start + 4 * acc++;
    if ((a & 0xFFFFFE) >= 0xFF8200 && (a & 0xFFFFFE) <= 0xFF82FE) {   // the blitter can write the video registers / palette (raster palette loads)
        m->blitBeam_ = static_cast<int>(when);
        m->wr8(a & 0xFFFFFE, static_cast<std::uint8_t>(v >> 8));
        m->wr8((a & 0xFFFFFE) + 1, static_cast<std::uint8_t>(v));
        m->blitBeam_ = -1;
        return;
    }
    a &= 0xFFFFFE;
    if (a + 1 < m->ram_.size()) { m->ram_[a] = v >> 8; m->ram_[a + 1] = static_cast<std::uint8_t>(v); }
}

} // namespace wst

namespace wst {
extern long long g_wstBlitT;

moira::u8 StMachine::read8(moira::u32 addr) const { alignBus(addr); return rd8(addr); }
void StMachine::write8(moira::u32 addr, moira::u8 val) const { alignBus(addr); wr8(addr, val); }

// ASE-style bus model (WST_ASEBUS=1): no per-instruction rounding; each CPU bus access is forced onto the 4-cycle MMU slot
// grid (a misaligned access waits 2 cycles), ROM is exempt, the MFP adds 4 and the ACIA syncs to the E clock (CPU/10) + 6.
void StMachine::alignBus(moira::u32 addr) const {
    if (!aseBus_) return;
    addr = maskAddr(addr);
    auto* self = const_cast<StMachine*>(this);
    const moira::i64 clock = self->getClock();
    if (addr >= romBase_ && addr < romBase_ + rom_.size()) return;
    if (addr >= 0xFFFC00 && addr <= 0xFFFC07) {
        moira::i64 toE = 10 - clock % 10;
        if (toE == 10) toE = 0;
        self->setClock(clock + toE + 6);
        return;
    }
    moira::i64 wait = (-clock) & 3;
    if (addr >= 0xFFFA00 && addr <= 0xFFFA2F) wait += 4;
    if (wait) self->setClock(clock + wait);
}

}  // namespace wst

namespace wst {

// TT shifter pictures (esp32ste tt.c, Hatari ioMemTabTT.c): $FF8262 bits 10-8 select the mode, bits 3-0 the palette bank; the 256-entry
// palette at $FF8400 is $0RGB. Modes 0-2 keep the ST/STE path; 4 (TT medium 640x480x4), 6 (TT high 1280x960x1) and 7 (TT low 320x480x8) are drawn here.
unsigned StMachine::linesPerFrame() const {
    if (!isTt_) return kLinesPerFrame;
    return (ports_[0xFF8262 - kPortsBase] & 7) == 6 ? 221u : kTtLinesPerFrame;
}

void StMachine::renderTtFrame() {
    const auto port = [this](moira::u32 a) { return ports_[a - kPortsBase]; };
    const unsigned mode = port(0xFF8262) & 7, bank = port(0xFF8263) & 15;
    unsigned w = 0, h = 0, planes = 0;
    switch (mode) {
    case 4: w = 640; h = 480; planes = 4; break;
    case 6: w = 1280; h = 960; planes = 1; break;
    case 7: w = 320; h = 480; planes = 8; break;
    default: ttShown_ = false; return;
    }
    const auto pal = [&](unsigned i) -> std::uint32_t {
        const unsigned a = 0xFF8400 + 2 * i;
        const unsigned v = (port(a) << 8) | port(a + 1);
        const unsigned r = (v >> 8) & 15, g = (v >> 4) & 15, b = v & 15;
        return 0xFF000000u | (r * 17u << 16) | (g * 17u << 8) | (b * 17u);
    };
    std::uint32_t colors[256];
    for (unsigned i = 0; i < 256; ++i) colors[i] = pal(i);
    ttFrame_.width = w; ttFrame_.height = h; ttFrame_.stride = w;
    ttFrame_.pixels.resize(static_cast<std::size_t>(w) * h);
    const std::uint32_t base = shifter_.baseAddress();
    const std::uint32_t lineBytes = w * planes / 8;
    const bool invert = planes == 1 && (port(0xFF8401 + bank * 32) & 1) != 0;   // mono: palette 0 bit 0 swaps ink and paper (as on the ST)
    for (unsigned y = 0; y < h; ++y) {
        std::uint32_t* out = &ttFrame_.pixels[static_cast<std::size_t>(y) * w];
        const std::uint32_t addr = base + y * lineBytes;
        if (addr + lineBytes > ram_.size()) { for (unsigned x = 0; x < w; ++x) out[x] = 0xFF000000u; continue; }
        for (unsigned x = 0; x < w; x += 16) {
            const std::uint8_t* grp = &ram_[addr + (x / 16) * planes * 2];
            unsigned words[8];
            for (unsigned p = 0; p < planes; ++p) words[p] = (grp[p * 2] << 8) | grp[p * 2 + 1];
            for (unsigned b = 0; b < 16; ++b) {
                const unsigned bit = 0x8000u >> b;
                if (planes == 1) { out[x + b] = ((words[0] & bit) != 0) != invert ? 0xFFFFFFFFu : 0xFF000000u; continue; }
                unsigned idx = 0;
                for (unsigned p = 0; p < planes; ++p) if (words[p] & bit) idx |= 1u << p;
                out[x + b] = colors[planes == 8 ? idx : bank * 16 + idx];
            }
        }
    }
    ttFrame_.frameNumber = shifter_.framebuffer().frameNumber;
    ttShown_ = true;
}

} // namespace wst
