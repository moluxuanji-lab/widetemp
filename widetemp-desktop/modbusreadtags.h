// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef MODBUSREADTAGS_H
#define MODBUSREADTAGS_H

#include <array>
#include <cstdint>

namespace ModbusReadTags {

inline constexpr int ResponsePayloadIndex = 9;

struct Block
{
    std::uint16_t address;
    std::uint16_t registers;

    constexpr int payloadBytes() const { return 2 * registers; }
};

// All tags in this map are FC03, unsigned and big-endian. Interpretation
// of status flags and version fields remains in the matching view decoder.
struct Tag
{
    std::uint16_t address;
    std::uint16_t registers;

    constexpr bool belongsTo(Block block) const
    {
        return address >= block.address && address + registers <= block.address + block.registers;
    }

    constexpr int responseIndex(Block block) const
    {
        return ResponsePayloadIndex + 2 * (address - block.address);
    }
};

inline constexpr Block Versions{0x0004, 6};
inline constexpr Tag VersionFormat{0x0004, 1};
inline constexpr Tag ApplicationVersion{0x0005, 1};
inline constexpr Tag VersionFlags{0x0006, 1};
inline constexpr Tag BootMajor{0x0007, 1};
inline constexpr Tag BootMinor{0x0008, 1};
inline constexpr Tag BootPatch{0x0009, 1};

inline constexpr Block Board{0x0040, 4};
inline constexpr Block LegacyUptime{0x0042, 2};
inline constexpr Tag BoardStatus{0x0040, 1};
inline constexpr Tag BoardFaults{0x0041, 1};
inline constexpr Tag UptimeSeconds{0x0042, 2};

inline constexpr Block Diagnostics{0x0300, 4};
inline constexpr Tag RequestCount{0x0300, 2};
inline constexpr Tag ExceptionCount{0x0302, 2};

static_assert(VersionFormat.belongsTo(Versions) && ApplicationVersion.belongsTo(Versions)
              && VersionFlags.belongsTo(Versions) && BootMajor.belongsTo(Versions)
              && BootMinor.belongsTo(Versions) && BootPatch.belongsTo(Versions));
static_assert(BoardStatus.belongsTo(Board) && BoardFaults.belongsTo(Board)
              && UptimeSeconds.belongsTo(Board) && UptimeSeconds.belongsTo(LegacyUptime));
static_assert(RequestCount.belongsTo(Diagnostics) && ExceptionCount.belongsTo(Diagnostics));

// Transaction ID is filled by the connection after choosing the request.
constexpr std::array<char, 12> request(Block block, std::uint8_t unit)
{
    return {0, 0, 0, 0, 0, 6, static_cast<char>(unit), 3,
            static_cast<char>(block.address >> 8), static_cast<char>(block.address & 0xff),
            static_cast<char>(block.registers >> 8), static_cast<char>(block.registers & 0xff)};
}

} // namespace ModbusReadTags

#endif
