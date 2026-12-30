// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// FujiNetLink — the SmartPort command surface FujiNetCard talks to.
//
// The card issues SmartPort commands; it does not care that the far end is a
// SLIP frame over loopback, a USB CDC device or, in a test, a table of canned
// replies. SpOverSlipLink is the production implementation and keeps every
// transport concern — framing, timeouts, the helper process, resync — to
// itself.
//
// The shared wire vocabulary (SpCommand / SpError / SpDeviceType / SpDevice)
// lives here rather than in the transport, because it belongs to the protocol
// both sides speak.

#ifndef POM2_FUJINET_LINK_H
#define POM2_FUJINET_LINK_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

enum SpCommand : uint8_t {
    kSpStatus     = 0x00,
    kSpReadBlock  = 0x01,
    kSpWriteBlock = 0x02,
    kSpFormat     = 0x03,
    kSpControl    = 0x04,
    kSpInit       = 0x05,
    kSpOpen       = 0x06,
    kSpClose      = 0x07,
    kSpRead       = 0x08,
    kSpWrite      = 0x09,
};

/// The most bytes a CONTROL list or a WRITE may carry to the peer, and a READ may ask of it.
/// FujiNet-PC copies the payload into a 767-byte buffer with no bound of its
/// own ([C] FujiNet firmware lib/bus/iwm/iwm.h `MAX_DATA_LEN 767` — :148,250
/// @ v1.5.2 a42569f, :100 @ 3e27b25 and master 8fde0c2c — filled by
/// Request::copy_payload's std::copy; the device's own code, FujiNet-PC being
/// that firmware built for a PC): a guest asking for more used to have up to
/// 64 KB of its RAM forwarded, i.e. guest-chosen bytes written past a buffer
/// in a host process POM2 often started itself (bug hunt 2026-12-03). A
/// STATUS list coming back is held to the same ceiling.
/// [B] Apple IIGS Firmware Reference (Addison-Wesley 1987) ch. 7 pp. 133,
///     135-136, 162, 164 (OCR) — 767 bytes is the SmartPort bus packet's own
///     limit: "All of the current implementations of the SmartPort utilizing
///     the SmartPort Bus have a limitation of 767 bytes" (Read byte count,
///     Control list; a command packet carries 0 to 767 data bytes).
inline constexpr std::size_t kSpMaxPayload = 767;

/// The parameter counts the spec tables give ([B] FujiNet wiki "Apple II SP
/// over SLIP" @ 21268d5, unchanged at wiki HEAD 3d5685a 2026-12-06 — the
/// protocol's own specification, by the project that defines it) and the one-larger form fujinet-lib uses to name a
/// NETWORK unit: STATUS/CONTROL count 4, unit at cmdList+5 → request byte 7;
/// READ/WRITE count 5, unit at cmdList+6 = the first address byte ([C]
/// fujinet-lib bus/apple2/sp_status_control_dispatch.s, sp_read_nw.s,
/// sp_write_nw.s @ 7c2d960; [C] FujiNet firmware lib/device/iwm/network.cpp
/// :530-535, :683-689, :734-740, :775-780 @ v1.5.2 a42569f — any other count
/// means unit 1 — and FujiIWMPacket::unit() @ HEAD 3e27b25).
inline constexpr uint8_t kSpStatusParams   = 3;
inline constexpr uint8_t kSpCharRwParams   = 4;

/// SmartPort status/error codes POM2 produces itself (the peer supplies its
/// own for everything else). [B] Apple IIGS Firmware Reference (Addison-
/// Wesley 1987) ch. 7, error table p. 156 (OCR): $11 BADUNIT, $1F NOINT,
/// $21 BADCTL, $27 IOERROR, $28 NODRIVE, $2B NOWRITE.
enum SpError : uint8_t {
    kSpOk          = 0x00,
    kSpBadCommand  = 0x01,
    kSpBadParamCount = 0x04, ///< Liron controller parameter count mismatch
    kSpBadUnit     = 0x11,   ///< unit 0 given a call it does not take
    kSpNoInterrupt = 0x1F,   ///< interrupts not supported (CONTROL 0/1 to unit 0)
    kSpBadCtl      = 0x21,   ///< status / control code not supported
    kSpIoError     = 0x27,
    kSpNoDevice    = 0x28,
    /// INIT's answer for the LAST device of the chain: it exists and has its
    /// bus ID. [C] FujiNet firmware lib/bus/iwm/iwm.cpp handle_init — :743-770
    /// @ v1.5.2 a42569f (`if (++it == end) status = 0xff`), :880-896 @ HEAD
    /// 3e27b25 (ENDOFCHAIN, iwm.h:53).
    kSpEndOfChain  = 0xFF,
    kSpWriteProt   = 0x2B,
};

/// DIB device-type bytes, verbatim from the FujiNet firmware's
/// `lib/bus/iwm/iwm.h` (SP_TYPE_BYTE_*; [C] :81-86 @ HEAD 3e27b25, :88-93
/// @ v1.5.2 a42569f). NOT the generic Apple IIgs SmartPort
/// type list — FujiNet allocates its own $1x range for its virtual devices.
enum SpDeviceType : uint8_t {
    kSpType35Disk   = 0x01,
    kSpTypeHardDisk = 0x02,
    kSpTypeScsi     = 0x03,
    kSpTypeFuji     = 0x10,   ///< the Fuji control device itself
    kSpTypeNetwork  = 0x11,   ///< the N: device
    kSpTypeCpm      = 0x12,
    kSpTypeClock    = 0x13,
    kSpTypePrinter  = 0x14,
    kSpTypeModem    = 0x15,
};

/// One device the peer reported, as decoded from its DIB (Status code $03).
struct SpDevice {
    uint8_t     unit     = 0;   ///< unit number the guest addresses
    std::string name;           ///< DIB ID string, trimmed
    uint8_t     type     = 0;
    uint8_t     subtype  = 0;
    uint32_t    blocks   = 0;   ///< 0 for character devices (N:, printer, …)

    /// Is this the printer?
    ///
    /// KEYED ON THE NAME, not the type byte, because the firmware's
    /// `iwmPrinter::create_dib_reply_packet` ([C] lib/device/iwm/printer.cpp:41
    /// @ 3e27b25, :41-42 still at master 8fde0c2c; absent in v1.5.2 a42569f, whose printer.cpp:51 sends
    /// SP_TYPE_BYTE_FUJINET_PRINTER) sets `dib.type =
    /// SP_TYPE_BYTE_FUJINET_MODEM` — the printer advertises
    /// itself as a MODEM. That is an upstream copy-paste bug; the DIB name is
    /// "PRINTER" and is correct. The proper type byte is accepted as well, so
    /// this keeps working once upstream fixes it — and a real modem is not
    /// mistaken for a printer because its name is "MODEM".
    bool isPrinter() const
    { return name == "PRINTER" || type == kSpTypePrinter; }

    /// Is this the modem? Its DIB is name "MODEM", type $15 in both
    /// revisions read ([C] fujinet-firmware lib/device/iwm/modem.cpp:1366-1371
    /// @ v1.5.2 a42569f, :1397-1399 @ HEAD 3e27b25). The type alone is not
    /// enough: HEAD's PRINTER also sends $15 (above), so a $15 named
    /// "PRINTER" is the printer. The loopback fence keys on this
    /// (FujiNetCard).
    bool isModem() const
    { return name == "MODEM" || (type == kSpTypeModem && name != "PRINTER"); }
};

/// The command surface. Every method is a SmartPort call; nothing here
/// exposes a socket, a thread or a frame.
class FujiNetLink
{
public:
    struct Response {
        bool                 replied = false;  ///< a matching frame came back
        uint8_t              status  = 0;      ///< SmartPort status from peer
        std::vector<uint8_t> data;
        bool ok() const { return replied && status == kSpOk; }
    };

    virtual ~FujiNetLink() = default;

    virtual bool                  isConnected() const = 0;
    virtual std::vector<SpDevice> devices() const = 0;
    virtual std::size_t           deviceCount() const = 0;

    /// `paramCount` / `netUnit`: the guest's own count and NETWORK unit,
    /// forwarded (kSpStatusParams above). The defaults are the spec's form.
    virtual Response status(uint8_t unit, uint8_t statusCode,
                            uint8_t paramCount = kSpStatusParams,
                            uint8_t netUnit = 0) = 0;
    virtual Response readBlock(uint8_t unit, uint32_t block) = 0;
    virtual Response writeBlock(uint8_t unit, uint32_t block,
                                const uint8_t* data, std::size_t n) = 0;
    virtual Response format(uint8_t unit) = 0;
    virtual Response control(uint8_t unit, uint8_t controlCode,
                             const uint8_t* list, std::size_t n,
                             uint8_t paramCount = kSpStatusParams,
                             uint8_t netUnit = 0) = 0;
    virtual Response init(uint8_t unit) = 0;
    virtual Response open(uint8_t unit) = 0;
    virtual Response close(uint8_t unit) = 0;
    virtual Response read(uint8_t unit, uint16_t byteCount,
                          uint32_t address,
                          uint8_t paramCount = kSpCharRwParams) = 0;
    virtual Response write(uint8_t unit, uint16_t byteCount,
                           uint32_t address, const uint8_t* data,
                           std::size_t n,
                           uint8_t paramCount = kSpCharRwParams) = 0;

    /// A guest reset does not tear the link down — the peer keeps its state —
    /// but the card must tell it the guest restarted.
    virtual void notifyGuestReset() = 0;
    /// Move the sequence number on and drop any half-decoded frame, telling
    /// the devices nothing (rewind, session load). Does NOT re-enumerate.
    virtual void resync() = 0;
};

} // namespace pom2

#endif // POM2_FUJINET_LINK_H
