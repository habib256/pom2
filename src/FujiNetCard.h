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

// FujiNetCard — a SmartPort controller whose devices live outside POM2.
//
// FujiNet (https://fujinet.online/) is an ESP32 peripheral whose `N:` network
// device is a deported TCP/IP stack (HTTP, TNFS, FTP, SSH, Telnet, JSON). On
// the Apple II EVERY FujiNet function — storage, N:, clock, printer, modem,
// CP/M — is a SmartPort unit, so relaying that one protocol relays them all:
// one card, not six.
//
// This card is a RELAY, not an emulation: calls go to a real FujiNet over
// SP-over-SLIP (SpOverSlipLink) — FujiNet-PC over loopback TCP, or, over a
// serial line, FujiNet-PC built with SLIP_PROTOCOL=COM. No ESP32 board
// firmware speaks SP-over-SLIP on its USB port ([C] fujinet-firmware
// lib/devrelay/README.md @ 3e27b25: "ESP: globbed, but DEV_RELAY_SLIP is
// never defined there"). The calls POM2 answers itself, and the fences:
// docs/dev/card-fujinet.md § FujiNet card: the guest side.
//
// ── Sources ───────────────────────────────────────────────────────────────
//
// MAME HAS NO FUJINET DEVICE to cross-check against. The references:
//
//   * the protocol spec: [B] FujiNet wiki "Apple II SP over SLIP", revision
//     of 2025-01-25 = wiki commit 21268d5, unchanged at wiki HEAD 3d5685a
//     (2026-12-06) — normative for framing and the request/response tables;
//   * the peer's own code: [C] fujinet-firmware (FujiNet-PC is that firmware
//     built for a PC) @ v1.5.2 a42569f, 3e27b25 and master 8fde0c2c;
//   * the working reference implementation in the FujiNet fork of AppleWin
//     ([D] FujiNetWIFI/AppleWin @ 67a5056: `source/SmartPortOverSlip.cpp`,
//     `source/devrelay/**`, `firmware/SPoverSLIP/spoverslip.s`),
//     GPL-2.0-or-later, so GPLv3-compatible — consulted, not copied;
//   * Apple IIc Technical Reference ch. 6 (Block Device I/O) and Apple IIgs
//     Firmware Reference ch. 7 (SmartPort Firmware) for the call convention
//     the spec supplements.
//
// ── How the trap works ────────────────────────────────────────────────────
//
// The slot ROM is synthesised by POM2 (no dump needed, same H1 pattern as
// ProDOSHardDiskCard) and does almost nothing. Both entry points funnel into
// the same tail; a `SEC`/`BCS` preamble at the ProDOS entry and a `BNE` from
// the SmartPort one pick the magic byte:
//
//     LDA #$65        ; $66 for the ProDOS entry
//     STA $C0n2       ; ← the trap: control passes to the host here
//     CMP #$01        ; turns A != 0 into carry-set
//     RTS
//
// `deviceSelectWrite` sees that store and does everything on the host: it
// reads the SmartPort parameter list out of emulated RAM, REWRITES THE RETURN
// ADDRESS ON THE STACK so the ROM's RTS lands after the three inline bytes a
// SmartPort call carries, performs the round trip, writes the response back
// into emulated RAM, and sets A/X/Y and the flags.
//
// Memory and CPU access go through Memory::memRead/memWrite and the M6502
// accessors, injected at plug time (as for SoftCardZ80): only the real dispatcher knows whether a
// ProDOS buffer currently resolves to main or aux RAM.
//
// ── What this card does NOT do ────────────────────────────────────────────
//
//   * //c-class machines. Their forced INTCXROM masks all slot ROM, so the
//     card is meaningful on II+ / //e only. On a real //c the FujiNet *is*
//     the SmartPort on the disk port, which would mean hanging the relay off
//     the on-board $C500 hole instead.
//   * Rewind. The peer is a live external device: rewinding past a WriteBlock
//     or an HTTP POST does not undo it. The ring keeps working; this card does
//     not roll back with it. See loadSnapshotState.

#ifndef POM2_FUJINET_CARD_H
#define POM2_FUJINET_CARD_H

#include "ChildProcess.h"
#include "SlotPeripheral.h"
#include "FujiNetLink.h"
#include "FujiNetNetwork.h"
#include "FujiNetTransport.h"

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

class Memory;
class M6502;

namespace pom2 {

class FujiNetCard : public SlotPeripheral
{
public:
    /// Its link's worker is joined by `stop()`, never under the state lock:
    /// a session load stops it first (SessionMachine.cpp), as Slot Config's
    /// rebuild does. The helper process is stopped detached either way.
    bool sessionReplacementReady() const override { return !transport_->isRunning(); }
    /// Slot 7 by default: the //e autostart scans it BEFORE the Disk II in
    /// slot 6, so a machine with a FujiNet attached boots straight into its
    /// CONFIG program — the arrangement fujinet-go-apple2-desktop ships.
    /// When no FujiNet answers, the ROM's boot path continues the scan
    /// ($FABA) so slot 6 still boots normally.
    static constexpr int kDefaultSlot = 7;

    /// Magic values the ROM stores to $C0n2 to enter the host: the ProDOS and
    /// SmartPort conventions carry their parameters in different places.
    static constexpr uint8_t kMagicSmartPort = 0x65;
    static constexpr uint8_t kMagicProDOS    = 0x66;
    static constexpr size_t kMaxPrinterSpoolBytes = 4u * 1024u * 1024u;

    /// The card is a DEVICE and must not know whether the far end is a socket,
    /// a serial device or a helper process, so the host implementations are
    /// injected. `makeFujiNetCard()` (FujiNetCardFactory.h, RUNTIME) is the
    /// only place that names SpOverSlipLink and FujiNetNetDevice.
    ///
    /// `transport` normally aliases `link` (SpOverSlipLink implements both);
    /// it is separate so a test can pair canned SmartPort replies with a real
    /// transport, or the reverse.
    FujiNetCard(int slot,
                std::unique_ptr<FujiNetLink> link,
                FujiNetTransport& transport,
                std::unique_ptr<FujiNetNetwork> network);
    ~FujiNetCard() override;

    int getSlot() const { return slot_; }

    /// Host wiring, at plug time. Without both of these the card answers
    /// every call with "no device" rather than misbehaving.
    void setMemory(Memory* m) { mem_ = m; }
    void setCpu(M6502* c)     { cpu_ = c; }

    /// The SmartPort command surface (owned by the card), exposed so the panel
    /// and the host can enumerate devices. The interface, not the concrete
    /// link: a test drives the card with canned replies and no peer.
    FujiNetLink&       link()       { return *link_; }
    const FujiNetLink& link() const { return *link_; }


    /// Transport lifecycle: arming a transport, starting and stopping the
    /// worker, counters — not part of the command surface. Never null.
    FujiNetTransport&       transportLink()       { return *transport_; }
    const FujiNetTransport& transportLink() const { return *transport_; }

    // ── Built-in N: (POM2's own network device) ───────────────────────────
    //
    // With this on, calls addressed to the peer's NETWORK unit are served by
    // POM2 out of host sockets instead of being forwarded. Everything else —
    // disks, CONFIG, the clock — still goes to the peer.
    //
    // It exists because the FujiNet desktop build's own N: answers the
    // guest's open with success and then never opens a socket. Turn it OFF
    // for a peer whose own N: works — and know that the peer's N: is NOT
    // behind POM2's loopback fence (docs/dev/card-fujinet.md § FujiNet card: the guest side).
    void setBuiltInNetwork(bool on) { builtInNetwork_ = on; }

    /// `uthernet_allow_loopback`: false (the default) closes the peer's MODEM
    /// unit, any unit whose DIB went unread, and every unit while the chain
    /// is unknown (no peer, or one still being enumerated) to
    /// OPEN / WRITE / CONTROL: a FujiNet modem dials any host, loopback
    /// included (defence in depth: FujiNet-PC's does not dial; see
    /// handleSmartPortCall). The built-in N: has its own copy of the key.
    void setAllowLoopback(bool allow) { allowLoopback_ = allow; }
    /// The built-in N: itself, for the host's settings (its loopback fence).
    FujiNetNetwork& network() { return *net_; }

    // ── Printer tap ───────────────────────────────────────────────────────
    //
    // Bytes the guest WRITEs to the peer's printer unit are also spooled
    // here, so POM2's own ImageWriter renders the job. The peer still prints
    // its own copy — this is a tap, not a diversion.
    //
    // Same `bytesWritten()` / `drainSpoolFrom()` contract as PrinterCard,
    // GrapplerCard and the SSC tap, so PrinterCoordinator drives it
    // through the shared `printerFeedCursor` handover rules unchanged.
    //
    // WHICH UNIT IS THE PRINTER: by its DIB **name**, not its type byte.
    // The FujiNet firmware's `iwmPrinter::create_dib_reply_packet`
    // ([C] lib/device/iwm/printer.cpp:41 @ 3e27b25, :41-42 still at master
    // 8fde0c2c; correct in v1.5.2 a42569f, printer.cpp:51) sets `dib.type =
    // SP_TYPE_BYTE_FUJINET_MODEM` — an upstream copy-paste bug. The name,
    // "PRINTER", is right, so POM2 keys on it; the correct type byte ($14)
    // is accepted too.
    /// Locked: written on the CPU thread, read on the UI thread.
    size_t bytesWritten() const;
    size_t drainSpoolFrom(size_t from, std::vector<uint8_t>& out) const;
    bool   drainPrinterSpool(std::size_t from, std::vector<uint8_t>& out,
                             std::size_t& next) const override
    { if (!hasPrinterUnit()) return false; next = drainSpoolFrom(from, out); return true; }
    const char* printerSpoolCard() const override { return "fujinet"; }
    /// Whether a printer unit was found in the peer's enumeration. Drives the
    /// panel's hint and lets MainWindow skip the card as a printer source.
    bool   hasPrinterUnit() const;

    // ── Helper process ────────────────────────────────────────────────────
    //
    // POM2 can START a FujiNet desktop build for the user, and reaps it on
    // exit — a helper left behind holds the loopback port the next session
    // wants to listen on.
    //
    // POM2 does NOT touch the helper's `fnconfig.ini`: it holds the user's
    // WiFi credentials, and the firmware's Apple default for Bus-over-IP is
    // already localhost:1985, what this card listens on ([C] fujinet-firmware
    // lib/config/fnConfig.h:42, :485-487 @ a42569f). If the user's FujiNet
    // points elsewhere, the panel says the helper started but never connected.
    //
    // Why the firmware is not built into POM2: docs/archive/fujinet_plan.md § 8.
    ChildProcess&       helper()       { return helper_; }
    const ChildProcess& helper() const { return helper_; }

    /// Start the configured helper. `exePath` empty = look for `fujinet` on
    /// PATH and in the usual install locations.
    bool startHelper(const std::string& exePath, std::string& errOut);

    // ── SlotPeripheral ────────────────────────────────────────────────────
    std::string_view name() const override { return "FujiNet"; }
    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    uint8_t slotRomRead      (uint8_t low8) override;
    /// The debugger's view of the page (the read has no side effect).
    bool    peekSlotRom(uint8_t low8, uint8_t& out) const override;
    void    onReset() override;

    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// Session form (kind 44, SessionCardsNet.cpp): `FNS` + version 1. The
    /// card keeps nothing the guest can read between two calls — each call
    /// is a whole round trip inside one bus write, on the CPU thread under
    /// the state lock, so no SmartPort packet is ever in flight at a
    /// capture. The relay, its device list and the built-in N:'s open
    /// channel are host side: a load closes the channel and resynchronises
    /// the link, and until a transport answers, every call gets the "no
    /// device" a dropped link already gives.
    void appendSessionState(std::vector<uint8_t>& out) const;
    bool loadSessionState(const uint8_t* data, std::size_t len);

    // ── Exposed for the smoke test ────────────────────────────────────────
    /// Number of SmartPort calls the card has serviced, and how many were
    /// answered locally (device-count queries) rather than forwarded.
    uint64_t callCount()  const { return callCount_; }
    uint64_t localCount() const { return localCount_; }

    /// True when the hand-assembled slot ROM did not fit its declared layout.
    /// Always false in a healthy build — `fujinet_rom_layout` asserts it, and
    /// mutation-checks that shrinking a region's budget trips it.
    bool romLayoutError() const { return romLayoutError_; }

private:
    /// Which unit the built-in N: answers on: whatever the peer calls its
    /// network device, or, when the peer has none or no peer has enumerated,
    /// the unit just past the peer's last device (1 with no peer). Sticky
    /// (`netUnit_`).
    uint8_t builtInNetUnit() const;

    /// Serve one SmartPort call from the built-in N: instead of the peer.
    /// Returns false when this call is not ours to answer.
    bool serveBuiltInNetwork(uint8_t command, uint8_t unit, uint16_t params,
                             uint16_t payload);

    std::unique_ptr<FujiNetNetwork> net_;
    bool                            builtInNetwork_ = false;
    /// Which unit the peer called its network device, REMEMBERED: the device
    /// list is cleared when a peer dies, which happens easily, and the
    /// built-in N: must not die with it. 0 = not seen yet.
    uint8_t          netUnit_ = 0;
    uint8_t          netOpenMode_ = 0;   ///< N1:'s OPEN mode, 0 when closed

    // ── ROM ───────────────────────────────────────────────────────────────
    void buildRom();

    // ── Trap handlers ─────────────────────────────────────────────────────
    void handleSmartPortCall();
    void handleProDosCall();

    /// STATUS to unit 0, code 0 — "how many devices are on this bus?". Answered
    /// from the link's enumeration WITHOUT a round trip, because a guest
    /// scanning the bus must get a sane answer even with no peer attached.
    void answerDeviceCount(uint16_t payloadAddr);

    // ── Guest memory helpers ──────────────────────────────────────────────
    // Everything goes through Memory so the current paging state decides
    // whether an address means main or aux RAM. Accesses to $C000-$CFFF are
    // refused: the range maps soft switches, slot ROM and expansion ROM.
    uint8_t  readGuest(uint16_t addr) const;
    void     writeGuest(uint16_t addr, uint8_t v);
    uint16_t readGuest16(uint16_t addr) const;
    /// Copy `n` bytes from the response into guest RAM at `addr`. Returns
    /// false (and copies nothing) if the range touches peripheral space.
    bool     writeGuestBlock(uint16_t addr, const uint8_t* p, std::size_t n);
    bool     readGuestBlock(uint16_t addr, uint8_t* p, std::size_t n) const;
    static bool rangeIsSafe(uint16_t addr, std::size_t n);

    /// Spool a successful printer WRITE for the host ImageWriter. No-op when
    /// `unit` is not the peer's printer.
    void tapPrinterWrite(uint8_t unit, const uint8_t* p, std::size_t n);

    /// Set the 6502 result registers and flags for a completed call.
    /// `status` is the SmartPort error code ($00 = success); `x`/`y` carry the
    /// transfer length where the command defines one.
    void finish(uint8_t status, uint8_t x = 0, uint8_t y = 0);

    int      slot_;
    Memory*  mem_ = nullptr;
    M6502*   cpu_ = nullptr;

    std::array<uint8_t, 256> rom_{};
    /// Set by buildRom() when a hand-assembled region overran its budget or
    /// stopped ending where the layout's hard-coded branch offsets assume.
    /// Read by `fujinet_card_smoke`; see SlotRomAsm.h for why it exists.
    bool                     romLayoutError_ = false;
    /// `transport_` is non-owning: it points into `link_` in the production
    /// wiring.
    std::unique_ptr<FujiNetLink> link_;
    FujiNetTransport*            transport_ = nullptr;
    ChildProcess             helper_;

    uint64_t callCount_  = 0;
    uint64_t localCount_ = 0;

    /// Printer tap spool. Written on the CPU thread (inside a SmartPort
    /// call) and drained on the UI thread once per frame, so it needs its
    /// own lock — every other member here is CPU-thread-only.
    mutable std::mutex   printerMtx_;
    std::deque<uint8_t> printerSpool_;
    size_t printerSpoolBase_ = 0;
    size_t printerSpoolTotal_ = 0;
    /// Logged once, not once per access: a program poking a bad parameter
    /// list would otherwise flood the log.
    bool     warnedUnsafeRange_ = false;
    /// The loopback fence on the peer's MODEM (handleSmartPortCall): the
    /// `uthernet_allow_loopback` key, via makeFujiNetCard / configureFujiNet.
    bool     allowLoopback_ = false;
    bool     warnedModemFence_ = false;
};

} // namespace pom2

#endif // POM2_FUJINET_CARD_H
