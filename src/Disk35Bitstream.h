// POM2 — GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <vector>
namespace pom2 {
// Capture timing stays in 125 ns units. Serialized source chunks are retained
// verbatim; writes overlay only the physical track/side under the head.
struct Disk35Bitstream {
    std::vector<uint8_t> raw;
    std::array<std::vector<uint32_t>, 160> transitions;
    std::array<uint32_t, 160> periods{};
    std::array<bool, 160> changed{};
    bool moof = false;
};
/// Decode one physical track of a capture into sectors: `sink(sector, data)`
/// at most once a sector, whose checksum (GCR) or CRC (MFM) holds.
///
/// `flux` (may be null) is the track's transition list, `period` its turn,
/// both in 125 ns ticks. It is read by INTERVALS, as a controller reads it:
/// each gap is a whole number of cells. A write is laid at the controller's
/// bit period, not the medium's (an IWM's 14 ticks against 14.32 on track 0),
/// so rounding ABSOLUTE times to the cell grid, as `cells` is made, slips a
/// bit every few dozen and loses every sector so written (2026-12-23).
/// `cells`, that grid, then supplies the sectors the intervals did not.
void decodeTrackSectors(const std::vector<uint8_t>& cells,
                        const std::vector<uint32_t>* flux, uint32_t period,
                        uint32_t bitTiming, bool mfm, int track, int head,
                        const std::function<void(int, const uint8_t*)>& sink);
}
