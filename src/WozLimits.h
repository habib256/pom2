// POM2 Apple II Emulator — GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace pom2::wozlimits {

inline constexpr std::size_t kMaxFileBytes = 16u << 20;
inline constexpr std::size_t kMaxTrackBits = 1u << 20;
inline constexpr std::size_t kMaxFluxTrackBytes = 1u << 20;
inline constexpr std::size_t kMaxExpandedBytes = 64u << 20;
inline constexpr int kNtscBusHz = 1022727;

inline int64_t fluxPeriodToLss(int64_t ticks, int busHz)
{
    return (ticks * busHz + 3999999) / 4000000;
}

inline std::size_t fluxCellCount(int64_t periodLss, int cellQuarters)
{
    return periodLss > 0 ? static_cast<std::size_t>((periodLss - 1) * 4 / cellQuarters + 1) : 0;
}

inline std::size_t fluxTrackAllocation(std::size_t cells, std::size_t encodedBytes)
{
    return cells + encodedBytes * 2 * sizeof(int);
}

} // namespace pom2::wozlimits
