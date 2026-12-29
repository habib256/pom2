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

// Cs8900aDevice — Crystal Semiconductor CS8900A "Crystal LAN" 10Base-T
// Ethernet MAC. This is the chip on the a2RetroSystems **Uthernet I**.
//
// Port of MAME `src/devices/machine/cs8900a.cpp` (GPL-2.0+, Rhett Aultman,
// itself a port of Spiro Trikaliotis' VICE CS8900 model). Line citations below
// are [D], against that file @ mame0289; POM2 is GPL-3.0, which GPL-2.0+ permits.
//
// Chip model in one paragraph
// ---------------------------
// The CS8900A exposes just 16 bytes of I/O space (mapped straight onto a
// slot's $C0nX device-select window by UthernetCard) and hides everything
// else behind a 4 KB indirect register file called the **PacketPage**.
// The host sets a PacketPage pointer at $C0nA/B, then reads or writes the
// data window at $C0nC/D; setting bit 15 of the pointer makes it
// auto-increment. Frames are not DMA'd anywhere — a received frame is
// deposited at PacketPage $0400 and read out a byte at a time through the
// RXTXDATA window at $C0n0/1, and a frame to send is written into that
// same window after arming TxCMD/TxLength.
//
// I/O space map ([B] DS271F2 §4.10 Table 18 p. 75; [D] MAME `cs8900a.cpp:50-70 @ mame0289`):
//
//   $C0n0/1   RXTXDATA   RW  receive-data pop / transmit-data push
//   $C0n2/3   RXTXDATA2  RW  32-bit alias of the above
//   $C0n4/5   TXCMD      -W  transmit command   → PacketPage $0144
//   $C0n6/7   TXLENGTH   -W  transmit length    → PacketPage $0146
//   $C0n8/9   INTSTQUEUE R-  interrupt status Q → PacketPage $0120
//   $C0nA/B   PP_PTR     RW  PacketPage pointer (bit 15 = auto-increment)
//   $C0nC/D   PP_DATA0   RW  PacketPage data window
//   $C0nE/F   PP_DATA1   RW  [D] MAME: the same word; [B] p.76: the upper
//                              word of a 32-bit access ([F] on an 8-bit bus)
//
// Transmit is a four-step handshake the model tracks in `txState_`
// ([D] `cs8900a.cpp:210-215 @ mame0289`): write TxCMD (→ GOT_CMD), write TxLength
// (→ GOT_LEN, if 3 <= len <= 1518), read BusST and observe Rdy4TxNOW
// (→ READ_BUSST), then push `len` bytes through RXTXDATA. The last byte
// releases the frame to the host backend.
//
// Receive is polled: reading the RxEvent status register at PacketPage
// $0124 pulls the next accepted frame out of the queue into PacketPage
// $0400 and flips `rxState_` to GOT_FRAME ([D] `cs8900a.cpp:938-980 @ mame0289`). The
// host then reads RxStatus, RxLength and the payload back through
// RXTXDATA. Reading RxEvent again before the payload is drained can be an
// "implied skip" when another frame is ready; an empty event leaves the
// committed frame's RxStatus intact.
//
// What POM2 changes vs MAME
// -------------------------
//   * MAME is *pushed* frames by `device_network_interface::recv_start_cb`
//     ([D] `cs8900a.cpp:1483-1512 @ mame0289`). POM2 has no such bus, so `pumpBackend()`
//     pulls from a `NetworkBackend` on the card's cycle hook and applies
//     the same `shouldAccept()` pre-filter before queueing.
//   * MAME's `assert()`-heavy accessors are replaced by clamped indexing:
//     a mis-decoded $C0nX must never take the emulator down.
//   * `machine().side_effects_disabled()` (MAME's debugger read guard) has
//     no POM2 equivalent; `peek()` provides the same side-effect-free read
//     for the debug panel.

#ifndef POM2_CS8900A_DEVICE_H
#define POM2_CS8900A_DEVICE_H

#include "NetworkBackend.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace pom2 {

class Cs8900aDevice
{
public:
    /// 16 visible I/O registers (`cs8900a.cpp` `CS8900_COUNT_IO_REGISTER`).
    static constexpr uint16_t kIoRegisterCount = 0x10;
    /// 4 KB PacketPage (`MAX_PACKETPAGE_ARRAY`).
    static constexpr uint16_t kPacketPageSize = 0x1000;
    /// Inbound queue backstop ([D] MAME `cs8900a.cpp:39 @ mame0289` MAX_FRAME_QUEUE_ENTRIES).
    static constexpr size_t kMaxFrameQueue = 4096;
    /// ...and the one that actually bounds it. [B] DS271F5 §1.1.2 p.8 /
    /// §4.1.1 p.41: a 4-Kbyte PacketPage that holds the registers and the
    /// frames; [F] the exact receive capacity is not stated. A 4096-ENTRY
    /// queue is ~6 MB of host memory and minutes of backlog. When the chip
    /// runs out of room it drops the frame ARRIVING — it has nowhere to put
    /// it — and counts it in RxMISS ([B] DS271F5 §4.4.14 p.61). Dropping
    /// the OLDEST instead, as the entry cap did, hands the guest packets whose
    /// senders gave up long ago and reorders every stream on the link.
    static constexpr size_t kMaxFrameQueueBytes = 4096;

    Cs8900aDevice();

    /// Full chip reset — the power-on register defaults of
    /// `cs8900a.cpp:286-342 @ mame0289`. [F] The IA is kept across a reset
    /// as POM2's stand-in for "undefined" ([B] DS271F5 §4.6.2 p.71); [E]
    /// MAME/VICE's "real HW keeps the last set address". See reset().
    void reset();

    /// $C0nX read / write. `ioAddress` is the low nibble of the slot's
    /// device-select address (0..15).
    uint8_t read(uint8_t ioAddress);
    void    write(uint8_t ioAddress, uint8_t value);

    /// Side-effect-free read for the debug panel — never advances the
    /// PacketPage pointer, never pops a frame, never arms a transmit.
    uint8_t peek(uint8_t ioAddress) const;

    /// Host transport. Not owned; may be null (the chip then behaves like
    /// a card with the cable unplugged).
    void setBackend(NetworkBackend* backend) { backend_ = backend; }
    NetworkBackend* backend() const { return backend_; }

    /// Drain the backend into the inbound queue, applying the chip's
    /// address filter first. Stands in for MAME's push-mode
    /// `recv_start_cb` ([D] `cs8900a.cpp:1483-1512 @ mame0289`).
    void pumpBackend();

    /// The individual address (IA) the guest programmed at PacketPage
    /// $0158. Zero until the driver writes one.
    const std::array<uint8_t, 6>& macAddress() const { return mac_; }
    /// Pre-seed the IA so a card has a plausible MAC before any driver
    /// runs. The real card has no EEPROM to read one from (UthernetCard.h).
    void setMacAddress(const std::array<uint8_t, 6>& mac);

    // ── Debug / UI introspection ──────────────────────────────────────
    bool     receiverEnabled()    const { return rxEnabled_; }
    bool     transmitterEnabled() const { return txEnabled_; }
    bool     promiscuous()        const { return recvPromiscuous_; }
    uint16_t packetPagePointer()  const { return packetPagePtr_; }
    size_t   queuedFrames()       const { return frameQueue_.size(); }
    uint64_t framesSent()         const { return framesSent_; }
    uint64_t framesReceived()     const { return framesReceived_; }
    uint64_t framesFiltered()     const { return framesFiltered_; }
    /// Frames the chip had nowhere to put — what RxMISS counts.
    uint64_t framesMissed()       const { return framesMissed_; }
    /// The transmit handshake's own state, so a test can assert that a
    /// restored snapshot left it COHERENT: `txState` is the four-step enum
    /// (0 = idle), and `txCount` may never exceed `txLength` — the release
    /// test is an equality, so a count above the length is a frame that can
    /// never be sent. See loadSnapshotState.
    uint8_t  txState()            const { return txState_; }
    uint16_t txCount()            const { return txCount_; }
    uint16_t txLength()           const { return txLength_; }
    uint8_t  rxState()            const { return rxState_; }
    /// Raw PacketPage window for the hex view. `len` is clamped.
    const uint8_t* packetPage() const { return packetPage_.data(); }

    // ── Snapshot / rewind ─────────────────────────────────────────────
    void appendSnapshotState(std::vector<uint8_t>& out) const;
    void loadSnapshotState(const uint8_t* data, std::size_t len);
    /// For a rewind replay's check (SlotPeripheral::appendReplayWitness):
    /// the blob less what the host feeds without the guest asking — the
    /// RxMISS count and BufEvent's RxMiss flag (a frame dropped for want of
    /// room) — and less the lifetime counters, which no program reads.
    void appendReplayWitness(std::vector<uint8_t>& out) const;

    // ── Session (docs/session-format.md, kind 42) ─────────────────────
    // Defined in SessionCardsNet.cpp. The rewind blob, then what it leaves
    // out because a rewind cannot keep it: the frames the chip has taken off
    // the wire and not yet handed over (its on-chip buffer memory, bounded
    // by kMaxFrameQueueBytes). They are the chip's, not the network's, so
    // pulling the cable does not lose them.
    void appendSessionState(std::vector<uint8_t>& out) const;
    /// Strict, like every session loader: false = refused. Validate on a
    /// detached chip first; a refused load leaves this one unspecified.
    bool loadSessionState(const uint8_t* data, std::size_t len);

private:
    // PacketPage accessors — clamped equivalents of MAME's GET_PP_*/
    // SET_PP_* macros ([D] `cs8900a.cpp:99-144 @ mame0289`).
    uint8_t  ppRead8 (uint16_t addr) const;
    uint16_t ppRead16(uint16_t addr) const;
    void     ppWrite8 (uint16_t addr, uint8_t  v);
    void     ppWrite16(uint16_t addr, uint16_t v);

    // [D] MAME `cs8900a.cpp:249-284 @ mame0289`
    void setTxStatus(bool ready, bool error);
    void setReceiver(bool enabled);
    void setTransmitter(bool enabled);

    // [D] MAME `cs8900a.cpp:410-489 @ mame0289` — address filter.
    bool shouldAccept(const uint8_t* buffer, int length, bool crcError,
                      bool* hashed, int* hashIndex, bool* correctMac,
                      bool* broadcast, bool* multicast) const;

    // [D] MAME `cs8900a.cpp:491-618 @ mame0289` — pop one accepted frame into PacketPage.
    uint16_t receiveFrame();
    /// The chip had nowhere to put an arriving frame: count it in RxMISS and
    /// flag it in BufEvent ([B] DS271F5 §4.4.14 p.61 / §4.4.13 p.60).
    void     noteMissedFrame();
    /// Filter and queue one frame arriving at the decoder.
    void     acceptArrival(const uint8_t* buf, int len, bool withFcs = false);
    /// Drop the frame being read, if any (Skip_1, ResetRxDMA).
    void     freeCommittedFrame();
    /// The internal decoder can see an explicit FCS. Host backends omit it.
    std::vector<uint8_t> outgoingFrame(bool internal = false) const;
    /// Decode CC_RXCTL into the filter booleans ([D] `cs8900a.cpp:802-814 @ mame0289`).
    /// Shared by the register write and by reset(), which used to leave them
    /// carrying the PREVIOUS configuration.
    void     decodeReceiveControl(uint16_t content);
    /// Build the next Interrupt Status Queue word from the event registers
    /// ([B] DS271F5 §4.4.5 p.53, §5.1 p.78). See the definition.
    void     latchInterruptStatusQueue();

    // [D] MAME `cs8900a.cpp:641-765 @ mame0289` — the RXTXDATA windows.
    void    writeTxBuffer(uint8_t value, bool oddAddress);
    uint8_t readRxBuffer(bool oddAddress);

    // [D] MAME `cs8900a.cpp:773-1007 @ mame0289` — register side effects.
    void sideEffectsWritePp(uint16_t ppAddress, bool oddAddress);
    void sideEffectsReadPp (uint16_t ppAddress, bool oddAddress);
    /// LineST as the physical link stands now (LinkOK = a backend that moves frames).
    uint16_t lineStatus() const;
    /// Read-to-clear, applied AFTER the word has been fetched.
    ///
    /// The event registers clear when read ([B] DS271F2 §4.4.3.3 p. 50, text), but a
    /// 16-bit register is fetched as two 8-bit accesses and `read()` calls
    /// sideEffectsReadPp BEFORE readRegister — clearing there would hand the
    /// driver a zeroed half of the very word it is reading. So the clear runs
    /// on the way out, on the high half.
    void sideEffectsAfterReadPp(uint16_t ppAddress, bool oddAddress);

    // [D] MAME `cs8900a.cpp:1013-1247 @ mame0289` — register-range decode.
    uint16_t readRegister(uint16_t ppAddress) const;
    void     writeRegister(uint16_t ppAddress, uint16_t value);

    // [D] MAME `cs8900a.cpp:1249-1260 @ mame0289`
    void autoIncrementPpPtr();

    std::array<uint8_t, 6>                    mac_{};
    std::array<uint32_t, 2>                   hashMask_{};
    std::array<uint8_t, kIoRegisterCount>     ioRegs_{};
    std::vector<uint8_t>                      packetPage_;
    uint16_t packetPagePtr_ = 0;

    // Receive filter — the decoded copy of CC_RXCTL that
    // `sideEffectsWritePp` maintains ([D] `cs8900a.cpp:802-814 @ mame0289`).
    uint16_t recvControl_     = 0;
    bool     recvBroadcast_   = false;
    bool     recvMac_         = false;
    bool     recvMulticast_   = false;
    bool     recvCorrect_     = false;
    bool     recvPromiscuous_ = false;
    bool     recvHashFilter_  = false;

    uint16_t txBuffer_ = 0;
    uint16_t rxBuffer_ = 0;
    uint16_t txCount_  = 0;
    uint16_t rxCount_  = 0;
    uint16_t txLength_ = 0;
    uint16_t rxLength_ = 0;

    uint8_t txState_ = 0;   // cs8900_tx_state_e
    uint8_t rxState_ = 0;   // cs8900_rx_state_e
    bool    txEnabled_ = false;
    bool    rxEnabled_ = false;

    /// Which halves of RxEvent have been read since the last frame pop
    /// ([D] MAME `cs8900a.cpp:399`, `:942-979 @ mame0289`).
    int rxEventReadMask_ = 3;

    struct QueuedFrame {
        std::vector<uint8_t> bytes;
        bool hashed = false;
        int hashIndex = 0;
        bool correctMac = false;   // DA = IA and IndividualA at arrival
        bool broadcast = false;    // DA = FF..FF and BroadcastA at arrival
        bool multicast = false;
        bool bufferCrc = false;
        bool iaHash = false;      // RxEvent bit 6, sampled at acceptance
        bool withFcs = false;     // bytes include the actual trailing check sequence
        bool hashedUnicast() const { return hashed && !broadcast && !multicast; }
    };
    std::deque<QueuedFrame> frameQueue_;
    /// Bytes held in `frameQueue_` — what kMaxFrameQueueBytes bounds.
    size_t   queueBytes_ = 0;
    /// Frames the chip had no room for, as RxMISS counts them. Lifetime
    /// total — the status panel's number, and never reset by a register read.
    uint64_t framesMissed_ = 0;
    /// What `framesMissed_` stood at when the guest last READ RxMISS. The
    /// register is a counter that clears on read (DS271F5 §4.4.14), so what
    /// it reports is the delta since that read; the lifetime total above is
    /// POM2's own bookkeeping and must not move with it.
    uint64_t rxMissReported_ = 0;
    /// A RxStatus read staged a frame the guest has not read RxEvent for yet
    /// (sideEffectsReadPp; the ISQ no longer sets it). That frame is already in the
    /// PacketPage (rxState_ GOT_FRAME, RxStatus, RxEvent), so the flag is
    /// chip state: in the rewind blob since version 3 and in the witness.
    bool     isqStagedFrame_ = false;
    // Latched on the enabled 511 -> 512 transition, even across a wrap.
    bool     rxMissPending_ = false;
    bool     txColPending_ = false;
    NetworkBackend* backend_ = nullptr;

    uint64_t framesSent_     = 0;
    uint64_t framesReceived_ = 0;
    uint64_t framesFiltered_ = 0;
};

} // namespace pom2

#endif // POM2_CS8900A_DEVICE_H
