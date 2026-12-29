#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>

// TT030 / Mega STE Zilog 8530 SCC at $FF8C80-$FF8C87 (A control $81, A data $83, B control $85, B data $87).
// Semantics follow Hatari's scc.c and esp32ste's Z8530 notes (reimplemented, no code copied): the WR0 pointer protocol and
// commands, WR/RR register files, the baud rate generator (zero-count external/status interrupts), transmitter with TBE and
// all-sent, a receive FIFO fed by the host, the six interrupt-pending bits in RR3A with the IUS priority chain, vectored
// interrupt acknowledge (WR2 + status bits, VIS / NV / status-high), software INTACK through RR2, master interrupt enable.
// Level 5 on the TT; the machine gates it with the VME mask $FF8E0D bit 5.
namespace wst {

class AtariScc {
public:
    static constexpr double kCpuHz = 8021247.0;      // the cycle unit of tick()
    AtariScc() { reset(); }
    void reset();
    bool handles(std::uint32_t a) const { return a >= 0xFF8C80 && a <= 0xFF8C87; }
    std::uint8_t read(std::uint32_t a);
    void write(std::uint32_t a, std::uint8_t v);
    void tick(std::uint64_t cycles);                 // BRG zero counts and the transmitters
    bool irq() const { return irq_; }                // INT line (WR9 MIE and an IP not masked by IUS)
    int acknowledge();                               // hardware INTACK: vector, or -1 when the chip does not drive one
    void receive(unsigned channel, std::uint8_t byte);   // a character arrives on a line
    std::function<void(unsigned, std::uint8_t)> onTransmit;   // host sink for characters sent on a channel

private:
    struct Chan {
        std::array<std::uint8_t, 16> wr{};
        std::uint8_t wr7p = 0x20;
        std::uint8_t rr1 = 0x07;
        bool tdrFull = false, tsrFull = false, txWritten = false;   // TX buffer / shift register state
        std::uint8_t tdr = 0, tsr = 0;
        std::int64_t txLeft = 0;                     // cycles until the shift register empties
        std::int64_t brgLeft = 0;
        bool zeroCount = false, rr0Latched = false;
        std::uint8_t rr0Latch = 0;                   // external status bits as latched
        std::deque<std::uint8_t> rx;
        bool breakAbort = false;
    };
    Chan ch_[2];
    std::uint8_t rr3_ = 0, ius_ = 0;                 // RR3A IP bits (5 RxA 4 TxA 3 ExtA 2 RxB 1 TxB 0 ExtB) and IUS (same order)
    unsigned active_ = 0;
    bool irq_ = false;

    void resetChannel(unsigned c, bool hw);
    std::uint8_t rr0(unsigned c);
    void command(unsigned c, std::uint8_t v);
    void writeReg(unsigned c, unsigned r, std::uint8_t v);
    std::uint8_t readReg(unsigned c, unsigned r);
    std::uint8_t readData(unsigned c);
    void writeData(unsigned c, std::uint8_t v);
    void updateIp(unsigned c);                       // recompute the Rx/Tx IP bits of a channel
    void setExt(unsigned c);                         // an external/status event happened
    void updateIrq();
    int statusCode() const;
    std::uint8_t vector(bool withStatusAlways) const;
    std::int64_t brgPeriod(unsigned c) const;
    std::int64_t byteCycles(unsigned c) const;
    void txDone(unsigned c);
};

} // namespace wst
