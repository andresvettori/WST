#pragma once
// Pasti .STX floppy image (read-only). Format knowledge from the public reverse-engineering notes
// (Pasti 0.4b by Ijor; Fritze, Putnik, Guerin, Pomarede) as implemented in Hatari's floppies/stx.c.
#include <cstdint>
#include <vector>

namespace wst {

struct StxSector {
    std::uint16_t bitPosition = 0;      // position of the ID field in the track (bits from the index)
    std::uint16_t readTime = 0;         // microseconds for the whole sector (0 = standard 32 us per byte)
    std::uint8_t idTrack = 0, idHead = 0, idSector = 0, idSize = 0;
    std::uint16_t idCrc = 0;
    std::uint8_t status = 0;            // FDC status bits: 0x01 variable timing, 0x08 CRC error, 0x10 RNF, 0x20 deleted, 0x80 fuzzy
    unsigned size = 0;                  // 128 << (idSize & 3)
    std::vector<std::uint8_t> data, fuzzy;   // empty when RNF / not fuzzy
    std::vector<std::uint8_t> timing;        // per 16 bytes (big endian words), empty = uniform
    bool rnf() const { return status & 0x10; }
    bool crcError() const { return status & 0x08; }
    bool deleted() const { return status & 0x20; }
};

struct StxTrack {
    unsigned track = 0, side = 0;
    unsigned bytes = 6250;                      // track length in MFM bytes
    std::vector<std::uint8_t> image;            // raw track dump (optional)
    std::vector<StxSector> sectors;             // ascending bitPosition
};

struct StxImage {
    std::vector<StxTrack> tracks;
    unsigned maxTrack = 0;                      // highest cylinder
    bool twoSides = false;
    const StxTrack* find(unsigned track, unsigned side) const;
    // Raw bytes of a track (the stored dump, or one synthesized from the sector list with standard gaps).
    std::vector<std::uint8_t> trackBytes(const StxTrack& t) const;
};

bool stxParse(const std::vector<std::uint8_t>& file, StxImage& out);
std::uint16_t stxCrc16(const std::uint8_t* p, std::size_t n, std::uint16_t crc = 0xFFFF);

}
