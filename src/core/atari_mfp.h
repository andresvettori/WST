#pragma once

#include <array>
#include <cstdint>

// Adapted from the MIT-licensed esp32ste MFP 68901 implementation.
// Copyright (c) 2026 Robert Lucencic. See THIRD_PARTY_NOTICES.md.

namespace wst {

class AtariMfp {
public:
    void reset();
    bool handles(std::uint32_t address) const;
    std::uint8_t read(std::uint32_t address) const;
    void write(std::uint32_t address, std::uint8_t value);
    bool interruptPending() const;

private:
    std::array<std::uint8_t, 24> registers_{};
    static constexpr std::uint32_t kBase = 0xFFFA01;

    unsigned registerIndex(std::uint32_t address) const;
};

} // namespace wst
