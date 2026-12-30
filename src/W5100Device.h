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

// W5100Device — WIZnet W5100 "hardwired TCP/IP" Ethernet controller, the
// chip on the a2RetroSystems **Uthernet II**.
//
// MAME has no W5100 device (its Apple II Ethernet support stops at the
// Uthernet I's CS8900A), so the reference here is AppleWin's
// `source/Uthernet2.cpp` + `source/W5100.h` (GPL-2.0+, Andrea Odetti),
// cross-checked against the WIZnet W5100 datasheet v1.2.8 and the
// Uthernet II manual (2018-11-17). Line citations below are [D] against
// AppleWin's `Uthernet2.cpp` @ d3c98bae (master of 2026-11-29; that file is
// unchanged since 3e8054b462), each one read there on 2026-12-04.
//
// Why this is NOT a packet-level model
// ------------------------------------
// The W5100 is not a NIC — it is a TCP/IP *offload engine*. The guest
// does not build IP headers or run a retransmit timer; it writes a
// destination address and a port into registers, issues CONNECT, and then
// pushes payload bytes at a ring buffer. All the protocol work happens
// inside the chip. That maps one-for-one onto host BSD sockets, which is
// exactly what this class does and what AppleWin does: each of the four
// W5100 sockets in TCP or UDP mode owns a real non-blocking host socket.
//
// The consequence is the headline feature: **Uthernet II works with no
// Ethernet backend at all.** A period IRC, telnet or FTP client talks
// TCP, so it runs over plain host sockets on any machine, no privileges,
// no libslirp. Only the two raw modes need a `NetworkBackend`:
//
//   MACRAW — socket 0 only, hands the guest whole Ethernet frames.
//   IPRAW  — the guest supplies an IP payload and a protocol number and
//            the chip frames it (this is how W5100 software does ICMP).
//
// Known limits: no ping is ever answered, whatever MR's Ping Block bit says
// ([B] data sheet v1.2.8 p. 20: only PB = 1 silences the chip), and an IPRAW
// SEND above 1480 bytes leaves as one oversized frame ([F] what the chip sends:
// it does not fragment, [B] p. 5; [B] its siblings leave the split to the host:
// W5100S v1.2.0 p. 42, W5300 v1.3.4 p. 73). A UDP SEND above 1472 is cut into
// 1472-byte datagrams, as those two and the W5200 do ([B] v1.4.0 p. 35, page
// image); [F] that the W5100 does. [B] WIZnet errata sheet v2.6 (2015): erratum 1, not
// modelled, loses a UDP/IPRAW SEND met by an arriving frame (no SEND_OK, Sn_TX_RD
// left behind; WIZnet has no fix but closing the socket); erratum 3, with SIPR
// 0.0.0.0 the chip ARPs for the gateway, not the target: macForAddress does too;
// erratum 2, not modelled: it answers the ARP request of a 0.0.0.0 node with the
// gateway's IP as target, where answerArp echoes 0.0.0.0.
//
// Memory map ([B] datasheet v1.2.8 § 2 p. 14, page image; [D] AppleWin `W5100.h:15-36` @ d3c98bae)
// ------------------------------------
//   $0000-$002F  common registers (mode, gateway, subnet, MAC, our IP,
//                retry timing, RX/TX memory-size allocation)
//   $0400-$07FF  four 256-byte socket register banks (S0..S3)
//   $4000-$5FFF  8 KB TX buffer, carved between sockets by TMSR
//   $6000-$7FFF  8 KB RX buffer, carved between sockets by RMSR
//
// The Uthernet II reaches all 32 KB through a 4-register indirect window
// ([B] datasheet v1.2.8 § 6.2 p. 60), which UthernetIICard maps onto $C0n4-7
// and this class implements as modeRegister/dataAddress/readData/writeData.
//
// Virtual DNS ([D] AppleWin `Uthernet2.cpp:32-37` @ d3c98bae)
// ----------------------------------
// An AppleWin extension the real card does not have: setting bit 3 of a
// socket's protocol nibble means "the destination is a hostname, not an
// IP". The length-prefixed name lives at socket-register offset $2A-$FF
// and OPEN resolves it into DIPR. Software detects the extension by
// reading PTIMER as 0. POM2 keeps it — it is what lets a guest reach
// `irc.libera.chat` without carrying its own resolver — but resolves off
// the CPU thread; see `resolveDns`.
//
// Threading: every entry point runs on the CPU thread under
// EmulationController's stateMutex. All host sockets are non-blocking and
// nothing here waits on the network. The one exception is the bounded DNS
// wait documented on `kDnsWaitMs`.

#ifndef POM2_W5100_DEVICE_H
#define POM2_W5100_DEVICE_H

#include "HostIoEpoch.h"
#include "NetworkBackend.h"
#include "NetworkValues.h"
#include "W5100Socket.h"   // W5100HostSocket, W5100SocketFactory

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace pom2 {

class W5100Resolver;

// ── W5100 memory map ([B] datasheet v1.2.8 pp. 14-31; [D] AppleWin `W5100.h:15-109` @ d3c98bae)
inline constexpr uint16_t kW5100Mr       = 0x0000;
inline constexpr uint16_t kW5100Gar0     = 0x0001;
inline constexpr uint16_t kW5100Gar3     = 0x0004;
inline constexpr uint16_t kW5100Subr0    = 0x0005;
inline constexpr uint16_t kW5100Subr3    = 0x0008;
inline constexpr uint16_t kW5100Shar0    = 0x0009;
inline constexpr uint16_t kW5100Shar5    = 0x000E;
inline constexpr uint16_t kW5100Sipr0    = 0x000F;
inline constexpr uint16_t kW5100Sipr3    = 0x0012;
inline constexpr uint16_t kW5100Ir       = 0x0015;
inline constexpr uint16_t kW5100Imr      = 0x0016;
inline constexpr uint16_t kW5100Rtr0     = 0x0017;
inline constexpr uint16_t kW5100Rtr1     = 0x0018;
inline constexpr uint16_t kW5100Rcr      = 0x0019;
inline constexpr uint16_t kW5100Rmsr     = 0x001A;
inline constexpr uint16_t kW5100Tmsr     = 0x001B;
inline constexpr uint16_t kW5100Ptimer   = 0x0028;
inline constexpr uint16_t kW5100Pmagic   = 0x0029;
inline constexpr uint16_t kW5100Uport1   = 0x002F;
inline constexpr uint16_t kW5100S0Base   = 0x0400;
inline constexpr uint16_t kW5100S3Max    = 0x07FF;
inline constexpr uint16_t kW5100TxBase   = 0x4000;
inline constexpr uint16_t kW5100RxBase   = 0x6000;
inline constexpr uint16_t kW5100MemMax   = 0x7FFF;
inline constexpr uint32_t kW5100MemSize  = 0x8000;

// Mode register bits.
inline constexpr uint8_t kW5100MrInd = 0x01;   // indirect bus mode
inline constexpr uint8_t kW5100MrAi  = 0x02;   // address auto-increment
inline constexpr uint8_t kW5100MrRst = 0x80;   // soft reset

// Socket mode register — protocol nibble.
inline constexpr uint8_t kW5100SnMrProtoMask = 0x0F;
inline constexpr uint8_t kW5100SnMrMf        = 0x40;  // MACRAW: filter by MAC
inline constexpr uint8_t kW5100SnMrClosed    = 0x00;
inline constexpr uint8_t kW5100SnMrTcp       = 0x01;
inline constexpr uint8_t kW5100SnMrUdp       = 0x02;
inline constexpr uint8_t kW5100SnMrIpRaw     = 0x03;
inline constexpr uint8_t kW5100SnMrMacRaw    = 0x04;
/// Virtual-DNS flag — POM2/AppleWin extension, not on real silicon.
inline constexpr uint8_t kW5100SnVirtualDns  = 0x08;

// Socket command register.
inline constexpr uint8_t kW5100SnCrOpen    = 0x01;
inline constexpr uint8_t kW5100SnCrListen  = 0x02;
inline constexpr uint8_t kW5100SnCrConnect = 0x04;
inline constexpr uint8_t kW5100SnCrDiscon  = 0x08;
inline constexpr uint8_t kW5100SnCrClose   = 0x10;
inline constexpr uint8_t kW5100SnCrSend    = 0x20;
/// SEND_MAC: UDP only — send the staged data to Sn_DIPR/Sn_DPORT using the
/// MAC already in Sn_DHAR instead of running ARP first ([B] W5100 data sheet
/// v1.2.8 § 4.2 "Sn_CR" p. 28, value $21). POM2 has no ARP on the socket path at all, so it is
/// the same transmission SEND performs.
inline constexpr uint8_t kW5100SnCrSendMac  = 0x21;
/// SEND_KEEP: send a 1-byte TCP keep-alive probe with no payload
/// ([B] W5100 data sheet v1.2.8 § 4.2 "Sn_CR" p. 28, value $22). Host TCP owns keep-alives, so the chip-level
/// answer is "accepted, nothing staged" — but it must still be ACCEPTED, or
/// a driver polling Sn_IR for SEND_OK after one spins forever.
inline constexpr uint8_t kW5100SnCrSendKeep = 0x22;
inline constexpr uint8_t kW5100SnCrRecv    = 0x40;

// Socket interrupt register bits ([B] data sheet v1.2.8 § 4.2 pp. 28-29). Write-1-to-clear.
inline constexpr uint8_t kW5100SnIrCon     = 0x01;  // connection established
inline constexpr uint8_t kW5100SnIrDiscon  = 0x02;  // termination requested or finished
inline constexpr uint8_t kW5100SnIrRecv    = 0x04;  // data staged in the RX ring
inline constexpr uint8_t kW5100SnIrTimeout = 0x08;  // ARP / TCP timeout
inline constexpr uint8_t kW5100SnIrSendOk  = 0x10;  // SEND completed

// Socket register offsets within a 256-byte bank.
inline constexpr uint8_t kW5100SnMr      = 0x00;
inline constexpr uint8_t kW5100SnCr      = 0x01;
inline constexpr uint8_t kW5100SnIr      = 0x02;
inline constexpr uint8_t kW5100SnSr      = 0x03;
inline constexpr uint8_t kW5100SnPort0   = 0x04;
inline constexpr uint8_t kW5100SnPort1   = 0x05;
inline constexpr uint8_t kW5100SnDhar0   = 0x06;
inline constexpr uint8_t kW5100SnDhar5   = 0x0B;
inline constexpr uint8_t kW5100SnDipr0   = 0x0C;
inline constexpr uint8_t kW5100SnDipr3   = 0x0F;
inline constexpr uint8_t kW5100SnDport0  = 0x10;
inline constexpr uint8_t kW5100SnDport1  = 0x11;
inline constexpr uint8_t kW5100SnMssr0   = 0x12;
inline constexpr uint8_t kW5100SnMssr1   = 0x13;
inline constexpr uint8_t kW5100SnProto   = 0x14;
inline constexpr uint8_t kW5100SnTos     = 0x15;
inline constexpr uint8_t kW5100SnTtl     = 0x16;
inline constexpr uint8_t kW5100SnTxFsr0  = 0x20;
inline constexpr uint8_t kW5100SnTxFsr1  = 0x21;
inline constexpr uint8_t kW5100SnTxRd0   = 0x22;
inline constexpr uint8_t kW5100SnTxRd1   = 0x23;
inline constexpr uint8_t kW5100SnTxWr0   = 0x24;
inline constexpr uint8_t kW5100SnTxWr1   = 0x25;
inline constexpr uint8_t kW5100SnRxRsr0  = 0x26;
inline constexpr uint8_t kW5100SnRxRsr1  = 0x27;
inline constexpr uint8_t kW5100SnRxRd0   = 0x28;
inline constexpr uint8_t kW5100SnRxRd1   = 0x29;
/// Virtual-DNS hostname area (POM2/AppleWin extension).
inline constexpr uint8_t kW5100SnDnsNameLen   = 0x2A;
inline constexpr uint8_t kW5100SnDnsNameBegin = 0x2B;
inline constexpr uint8_t kW5100SnDnsNameEnd   = 0xFF;
inline constexpr uint8_t kW5100SnDnsNameCpty  =
    static_cast<uint8_t>(kW5100SnDnsNameEnd - kW5100SnDnsNameBegin);

// Socket status register values.
inline constexpr uint8_t kW5100SnSrClosed      = 0x00;
inline constexpr uint8_t kW5100SnSrInit        = 0x13;
/// The rest of the TCP status ladder ([B] W5100 data sheet v1.2.8 § 4.2
/// "Sn_SR" pp. 29-31: FIN_WAIT/CLOSING/TIME_WAIT/LAST_ACK p. 31). Of the
/// four intermediate closing states POM2 shows two, and only while a DISCON
/// waits for a host-side TX tail to drain: FIN_WAIT (from ESTABLISHED) and
/// LAST_ACK (from CLOSE_WAIT). The FIN itself is the host socket's
/// bookkeeping. The others are named so no code invents its own and so a
/// reader can tell "not modelled" from "not known".
inline constexpr uint8_t kW5100SnSrListen      = 0x14;
inline constexpr uint8_t kW5100SnSrSynSent     = 0x15;
inline constexpr uint8_t kW5100SnSrSynRecv     = 0x16;
inline constexpr uint8_t kW5100SnSrEstablished = 0x17;
inline constexpr uint8_t kW5100SnSrFinWait     = 0x18;
inline constexpr uint8_t kW5100SnSrClosing     = 0x1A;
inline constexpr uint8_t kW5100SnSrTimeWait    = 0x1B;
inline constexpr uint8_t kW5100SnSrLastAck     = 0x1D;
/// Peer sent FIN: the guest may still SEND its remaining data and must
/// answer with DISCON/CLOSE ([B] W5100 data sheet v1.2.8 § 4.2 "Sn_SR" p. 30).
inline constexpr uint8_t kW5100SnSrCloseWait   = 0x1C;
inline constexpr uint8_t kW5100SnSrUdp         = 0x22;
inline constexpr uint8_t kW5100SnSrIpRaw       = 0x32;
inline constexpr uint8_t kW5100SnSrMacRaw      = 0x42;

class W5100Device
{
public:
    static constexpr size_t kSocketCount = 4;

    /// How long `openSocket` will wait for an in-flight virtual-DNS
    /// lookup before giving up and leaving DIPR at 0.0.0.0. The lookup
    /// itself runs on a detached thread and its answer is cached, so a
    /// guest that retries after the (expected) failed connect gets the
    /// address instantly. Bounded because this runs on the CPU thread:
    /// a plain blocking getaddrinfo() could stall emulation for seconds.
    static constexpr int kDnsWaitMs = 120;

    /// Swap the socket factory; null takes it away. With none, OPEN in TCP
    /// or UDP leaves the socket CLOSED (`uthernet_slirp_restricted`, the WASM
    /// build): the device never builds host sockets itself. Production wiring
    /// goes through setW5100HostAccess (W5100HostSockets.h), both ways.
    void setSocketFactory(std::unique_ptr<W5100SocketFactory> factory);
    /// Injected for the same reason as the socket factory: the resolver
    /// owns worker threads, which a device may not acquire itself. Null =
    /// virtual DNS answers 0.0.0.0 (the extension's "failed").
    void setNameResolver(std::unique_ptr<W5100Resolver> resolver);
    bool hasSocketFactory() const { return socketFactory_ != nullptr; }
    bool hasNameResolver() const { return resolver_ != nullptr; }

    W5100Device();
    ~W5100Device();

    W5100Device(const W5100Device&) = delete;
    W5100Device& operator=(const W5100Device&) = delete;

    /// `powerCycle` false = the MR RST soft reset (registers and buffers
    /// clear, the indirect data address survives — [B] Uthernet II manual
    /// p. 10). True additionally drops caches and the data address.
    void reset(bool powerCycle);

    // ── Indirect bus interface (Uthernet II $C0n4-$C0n7) ──────────────
    uint8_t  modeRegister() const { return modeRegister_; }
    void     setModeRegister(uint8_t value);
    uint16_t dataAddress() const { return dataAddress_; }
    void     setDataAddressHigh(uint8_t v)
    {
        dataAddress_ = static_cast<uint16_t>((v << 8) | (dataAddress_ & 0x00FF));
    }
    void     setDataAddressLow(uint8_t v)
    {
        dataAddress_ = static_cast<uint16_t>(v | (dataAddress_ & 0xFF00));
    }
    /// Read/write through the data port, honouring MR's auto-increment.
    uint8_t readData();
    void    writeData(uint8_t value);

    // ── Direct addressing (used by the tests and the debug panel) ─────
    uint8_t readValueAt(uint16_t address);
    void    writeValueAt(uint16_t address, uint8_t value);
    /// Side-effect-free: no packet pull, no command dispatch.
    uint8_t peekValueAt(uint16_t address) const;

    /// Service in-flight non-blocking connects. Called from the card's
    /// cycle hook.
    void poll();

    /// The /INT pin (pin 56, active low) as a level: asserted while any IR
    /// bit is set whose IMR bit is set. [B] W5100 data sheet v1.2.8 § 4.1
    /// IR p. 22 ("The /INT signal retain low as long as any masked signal is
    /// set") and IMR p. 23 (text layer). The card wires it to the slot's
    /// /IRQ (UthernetIICard::updateIrq).
    bool interruptAsserted() const { return (interruptRegister() & mem(kW5100Imr)) != 0; }

    /// Host transport for MACRAW / IPRAW. Not owned; may be null.
    void setBackend(NetworkBackend* backend) { backend_ = backend; }
    NetworkBackend* backend() const { return backend_; }

    /// Virtual DNS overlays the read-only marker 0 on PTIMER. Disabling
    /// it exposes the stock register (default $28).
    void setVirtualDnsEnabled(bool enabled);
    bool virtualDnsEnabled() const { return virtualDns_; }

    /// Let the guest reach 127.0.0.0/8 through the emulated card.
    ///
    /// OFF by default, and that default is a security boundary rather than a
    /// preference: the guest's TCP/UDP sockets are HOST sockets, so a program
    /// running on the emulated Apple II can open 127.0.0.1:<anything> and talk
    /// to services the host only ever meant to expose to itself — POM2's own
    /// AI control server among them, which treats a loopback peer with no
    /// Origin as native and answers /mem, /disk and /reset. Nothing an Apple II
    /// program legitimately does needs the host's loopback interface.
    ///
    /// The wiring point for the escape hatch is `configureUthernetII` in
    /// NetworkCardSettings.cpp:
    ///     card.chip().setAllowLoopback(
    ///         settings.getBool("uthernet_allow_loopback", false));
    /// for the user who deliberately runs a server on the host and wants the
    /// guest to reach it.
    void setAllowLoopback(bool allow) { allowLoopback_ = allow; }
    bool allowLoopback() const { return allowLoopback_; }
    /// POM2's own listening ports on this host, AS CONFIGURED (the AI control
    /// server, the SSC telnet listeners, the FujiNet relays): Sn_PORT may not
    /// claim one, and LISTEN may not take one while its server is stopped —
    /// an agent dialling it would hand its X-POM2-Token to the guest. The
    /// owner passes them (NetworkCardSettings.cpp); a device may not reach up
    /// into the UI layer for them. Survives a chip reset: host configuration.
    void setOwnListenerPorts(std::vector<uint16_t> ports) { ownListenerPorts_ = std::move(ports); }
    const std::vector<uint16_t>& ownListenerPorts() const { return ownListenerPorts_; }

    // ── Introspection for the status panel ────────────────────────────
    struct SocketInfo {
        uint8_t  mode          = 0;
        uint8_t  status        = 0;
        uint16_t localPort     = 0;
        uint16_t remotePort    = 0;
        uint32_t remoteIp      = 0;   // network byte order
        uint16_t rxPending     = 0;
        uint16_t txPending     = 0;
        uint16_t rxCapacity    = 0;
        uint16_t txCapacity    = 0;
        bool     hasHostSocket = false;
    };
    SocketInfo socketInfo(size_t i) const;
    std::array<uint8_t, 6> macAddress() const;
    uint32_t localIp() const;   // network byte order

    uint64_t bytesSent()     const { return bytesSent_; }
    uint64_t bytesReceived() const { return bytesReceived_; }

    // ── Snapshot / rewind ─────────────────────────────────────────────
    void appendSnapshotState(std::vector<uint8_t>& out) const;
    void loadSnapshotState(const uint8_t* data, std::size_t len);
    /// Sn_IR of the four sockets, for the card's record to carry beside this
    /// one (UthernetIICard::appendSnapshotState), and its restore — only for
    /// a socket that came back open, the raw modes: a closed one keeps the
    /// zero clearSocket gave it.
    void appendSocketInterrupts(std::vector<uint8_t>& out) const
    {
        for (const Socket& s : sockets_) out.push_back(s.interrupt);
    }
    void restoreRawSocketInterrupts(const uint8_t* four)
    {
        for (std::size_t i = 0; i < kSocketCount; ++i)
            if (sockets_[i].status == kW5100SnSrMacRaw || sockets_[i].status == kW5100SnSrIpRaw)
                sockets_[i].interrupt = four[i] & 0x1F;
    }

private:
    /// Injected by setSocketFactory; null: TCP and UDP stay CLOSED.
    std::unique_ptr<W5100SocketFactory> socketFactory_;
    /// One of the chip's four sockets. `host` is the host socket in TCP/UDP
    /// mode and null otherwise; the raw modes go out through the NetworkBackend.
    struct Socket {
        uint16_t transmitBase    = 0;
        uint16_t transmitSize    = 0;
        uint16_t receiveBase     = 0;
        uint16_t receiveSize     = 0;
        uint16_t registerAddress = 0;

        /// Free-running RX write counter. The chip owns this one; the
        /// guest only moves the matching read cursor (SN_RX_RD).
        uint16_t rxWrite = 0;
        /// Bytes currently staged in the RX ring (SN_RX_RSR).
        uint16_t rxSize  = 0;

        /// The host socket, or null when this W5100 socket is closed. An
        /// owning handle rather than a raw fd: the interface is what a test
        /// substitutes to drive device behaviour without opening anything.
        std::unique_ptr<W5100HostSocket> host;
        uint8_t status     = kW5100SnSrClosed;
        /// Sn_IR, the socket's interrupt register ([B] data sheet v1.2.8 § 4.2 p. 28). Backed
        /// by a real byte rather than by `memory_`: the register is
        /// write-1-to-clear, which the plain register file cannot express.
        /// Not in the rewind blob: a TCP/UDP socket comes back CLOSED and
        /// clearSocket zeroes this (a pending CON/RECV would describe a
        /// connection that no longer exists); a MACRAW/IPRAW socket comes back
        /// open with it restored from the record's tail (since 2026-12-20; the
        /// session form always kept it, SessionCardsNet.cpp).
        uint8_t interrupt  = 0;
        /// Per-protocol header the chip prepends to received data in the
        /// RX ring ([B] W5100 datasheet v1.2.8 §§ 5.2.2-5.2.4 pp. 52, 58-59;
        /// [D] AppleWin `Uthernet2.cpp:212-234` @ d3c98bae): none for TCP,
        /// IP+port+len for UDP, IP+len for IPRAW, len for MACRAW.
        uint8_t headerSize = 0;

        /// LISTEN answered "unsupported" at least once since the last power
        /// cycle or Ctrl-Reset (kept across the MR RST soft reset, for the
        /// reason warnedCauses_ gives). The canonical W5100 server loop is
        /// `socket(); listen();` retried for ever, and every iteration used to cost one unbuffered
        /// log write — on the CPU thread, under stateMutex. Deliberately NOT
        /// cleared by clearSocket(): the loop re-OPENs before each LISTEN, so
        /// a flag the OPEN resets warns just as often as no flag at all.
        bool listenWarned = false;

        /// TCP bytes accepted from the guest (SEND already completed and
        /// freed the TX ring) but not yet taken by the host socket — a
        /// slow peer makes sendto() return short or EAGAIN, and dropping
        /// the tail silently corrupted the stream. Host-side only, never
        /// snapshotted (a restored connection is demoted to CLOSED anyway).
        std::vector<uint8_t> pendingTx;
        /// DISCON arrived with `pendingTx` still owed: the chip sends its FIN
        /// after the data (Sn_SR FIN_WAIT, or LAST_ACK from CLOSE_WAIT), so
        /// `poll()` closes once it drains and raises Sn_IR DISCON.
        bool closeAfterTx = false;

        bool isOpen() const
        {
            return host != nullptr &&
                   (status == kW5100SnSrEstablished ||
                    status == kW5100SnSrCloseWait ||
                    status == kW5100SnSrUdp);
        }
    };

    // Memory helpers.
    uint8_t  mem(uint16_t a) const { return memory_[a & kW5100MemMax]; }
    void     setMem(uint16_t a, uint8_t v) { memory_[a & kW5100MemMax] = v; }
    uint16_t readNetworkWord(uint16_t a) const;
    uint32_t readAddress(uint16_t a) const;

    // Socket lifecycle ([D] AppleWin `Uthernet2.cpp:910-1102` @ d3c98bae).
    void setSocketStatus(size_t i, uint8_t status);
    /// Set bits in Sn_IR. [B] W5100 data sheet v1.2.8 § 4.2 "Sn_IR" pp. 28-29:
    /// a bit stays set until the host writes a 1 to it, and the matching IR
    /// bit follows it.
    void raiseSocketIrq(size_t i, uint8_t bits);
    void clearSocket(size_t i);
    void openSystemSocket(size_t i, W5100SocketKind kind, uint8_t status);
    void openSocket(size_t i);
    void closeSocket(size_t i);
    void connectSocket(size_t i);
    void listenSocket(size_t i);
    /// A socket command (OPEN, CONNECT, SEND, RECV, CLOSE…) is where this
    /// chip's conversation with the host moves: no Step Back replays across
    /// one (HostIoEpoch.h). Register reads and address writes — a driver's
    /// polling — are not exchanges. (Inline here: W5100Device.cpp is at its
    /// line ceiling.)
    void setCommandRegister(size_t i, uint8_t value)
    {
        pom2::noteHostExchange();
        // A Step Back replay opens, sends and closes nothing on the host: the
        // exchange just counted gives it up, and an exact one never comes
        // here (HostIoEpoch.h, HostReplayMute).
        if (pom2::HostReplayMute::active()) return;
        runSocketCommand(i, value);
    }
    void runSocketCommand(size_t i, uint8_t value);
public:
    /// A socket with a live host side: reloading the chip's state closes it.
    bool anyHostSocketOpen() const
    {
        for (const Socket& s : sockets_) if (s.host != nullptr) return true;
        return false;
    }

    // ── Rewind replay witness (SlotPeripheral::appendReplayWitness) ──────
    // What a replay of a rewind frame must arrive on: the registers the
    // guest writes and reads back. The host fills the rest — the RX ring
    // and its cursors (a raw socket receives off the backend in poll(); each
    // frame taken counts as an exchange, so no replay spans one: uncounted,
    // a frame staged between a rewind frame and the present was dropped by
    // the landing, the witness blind to it), Sn_RX_RSR, Sn_IR / IR, Sn_SR (a peer's
    // connection events), the TX ring's pointers (moved as the host drains a
    // send), UIPR / UPORT (an ICMP unreachable) — and a restore demotes a
    // socket with a host side to CLOSED, zeroing its pointers, so none of
    // those could be arrived on. PTIMER is guest state with virtual DNS off.
    // The TX buffer, which only the guest writes, is txBufferBytes(); the
    // card hashes it (UthernetIICard.cpp). Inline: W5100Device.cpp is at its
    // line ceiling.
    void appendReplayWitnessRegisters(std::vector<uint8_t>& out) const
    {
        out.push_back(modeRegister_);
        out.push_back(static_cast<uint8_t>(dataAddress_));
        out.push_back(static_cast<uint8_t>(dataAddress_ >> 8));
        for (uint16_t a = kW5100Mr; a < kW5100Ptimer; ++a)
            if (a != kW5100Ir) out.push_back(mem(a));
        if (!virtualDns_) out.push_back(mem(kW5100Ptimer));
        out.push_back(mem(kW5100Pmagic));
        for (size_t i = 0; i < kSocketCount; ++i) {
            const uint16_t base = static_cast<uint16_t>(kW5100S0Base + i * 0x100);
            out.push_back(mem(static_cast<uint16_t>(base + kW5100SnMr)));
            for (uint16_t r = kW5100SnPort0; r <= kW5100SnTtl; ++r)
                out.push_back(mem(static_cast<uint16_t>(base + r)));
            for (uint16_t r = kW5100SnDnsNameLen; r <= kW5100SnDnsNameEnd; ++r)
                out.push_back(mem(static_cast<uint16_t>(base + r)));
        }
    }
    const uint8_t* txBufferBytes() const { return memory_.data() + kW5100TxBase; }
    static constexpr std::size_t kTxBufferBytes = kW5100RxBase - kW5100TxBase;

    // ── Session (docs/session-format.md, kind 43) ─────────────────────
    // Defined in SessionCardsNet.cpp (this file's .cpp is at its line
    // ceiling, tools/file_size_budget.txt). Unlike the rewind blob, the
    // session form keeps Sn_IR and every byte staged in the RX ring, and it
    // is the chip AS THE GUEST FINDS IT WITH THE CABLE PULLED: a socket
    // that had a peer (SYN_SENT, ESTABLISHED, CLOSE_WAIT, FIN_WAIT,
    // LAST_ACK) is written SOCK_CLOSED with Sn_IR TIMEOUT; one with none
    // (INIT, LISTEN, UDP, IPRAW, MACRAW) goes on. Sources at the definition.
    static constexpr std::size_t kSessionStateBytes =
        4 + 1 + 2 + (kW5100Uport1 + 1) + (kW5100S3Max + 1 - kW5100S0Base) +
        (kW5100MemSize - kW5100TxBase) + kSocketCount * 6;
    void appendSessionState(std::vector<uint8_t>& out) const;
    /// Strict: the exact length, only the statuses a session can carry,
    /// bounded staged lengths and versioned RX counters. False = refused; the
    /// chip is then memory-safe but unspecified, so validate on a detached
    /// device first (SessionCardsNet.cpp does). Host sockets are closed.
    bool loadSessionState(const uint8_t* data, std::size_t len);
    /// After a load, the sockets that need a host side (UDP, INIT, LISTEN)
    /// get it back the way a guest OPEN / LISTEN would — the same factory,
    /// local-port and loopback fences — on the card's first access or
    /// poll, on the CPU thread, once the host has configured the card.
    /// Inline because UthernetIICard.cpp calls it and several tests link
    /// that file without the session layer.
    bool sessionReattachPending() const { return reattachPending_; }
    void reattachSessionSockets()
    {
        reattachPending_ = false;
        for (size_t i = 0; i < kSocketCount; ++i) {
            const uint8_t st = sockets_[i].status;
            if (st != kW5100SnSrUdp && st != kW5100SnSrInit && st != kW5100SnSrListen) continue;
            // openSystemSocket starts from clearSocket, which zeroes Sn_IR:
            // the bits the guest has not acknowledged are its own, keep them.
            const uint8_t pending = sockets_[i].interrupt;
            openSystemSocket(i, st == kW5100SnSrUdp ? W5100SocketKind::Udp : W5100SocketKind::Tcp,
                             st == kW5100SnSrUdp ? kW5100SnSrUdp : kW5100SnSrInit);
            bool ok = sockets_[i].host != nullptr;
            // LISTEN through the guest's own path: loopback opt-in, local
            // port fence, one listener per port. Its refusal, or no host
            // socket at all, is the one LISTEN already answers: SOCK_CLOSED
            // + TIMEOUT. A UDP / INIT socket the host cannot reopen reads
            // SOCK_CLOSED, as an OPEN the host refused does.
            if (ok && st == kW5100SnSrListen) {
                listenSocket(i);
                ok = sockets_[i].status == kW5100SnSrListen;
            }
            if (!ok && sockets_[i].status != kW5100SnSrClosed) clearSocket(i);
            sockets_[i].interrupt = static_cast<uint8_t>(
                pending | (!ok && st == kW5100SnSrListen ? kW5100SnIrTimeout : 0));
        }
    }
private:
    bool reattachPending_ = false;

    // Buffer geometry ([D] AppleWin `Uthernet2.cpp:441-547` @ d3c98bae).
    void     setTxSizes(uint8_t value);
    void     setRxSizes(uint8_t value);
    /// Re-fit rxWrite/rxSize to the socket's (possibly just rebuilt)
    /// ring geometry so no later ring arithmetic can underflow — a guest
    /// shrinking RMSR under staged data, or a crafted snapshot, used to
    /// make ringFreeRoom() wrap to ~64 K.
    void     clampRingState(size_t i);
    uint16_t txDataSize(size_t i) const;
    uint8_t  txFreeSizeRegister(size_t i, unsigned shift) const;
    uint8_t  rxDataSizeRegister(size_t i, unsigned shift) const;
    void     resetRxTxBuffers(size_t i);
    void     updateRsr(size_t i);

    // RX ring writers ([D] AppleWin `Uthernet2.cpp:119-180` @ d3c98bae).
    void ringWrite8(size_t i, uint8_t v);
    void ringWrite16(size_t i, uint16_t v);
    void ringWriteData(size_t i, const uint8_t* data, size_t len);
    bool ringHasRoomFor(size_t i, size_t len) const;
    uint16_t ringFreeRoom(size_t i) const;

    // Receive paths ([D] AppleWin `Uthernet2.cpp:549-770` @ d3c98bae).
    void receiveOnePacket(size_t i);
    void receiveOnePacketFromSocket(size_t i);
    void receiveOnePacketRaw();
    /// An ARP request for SIPR is answered here, as the chip does in hardware.
    /// True when `frame` was ARP (answered or not): nothing else takes it.
    bool answerArp(const uint8_t* frame, int len);
    void receiveOnePacketMacRaw(size_t i, const uint8_t* data, int size);
    void receiveOnePacketIpRaw(size_t i, const uint8_t* payload, size_t len,
                               uint32_t source);

    // Transmit paths ([D] AppleWin `Uthernet2.cpp:772-895` @ d3c98bae).
    void sendData(size_t i);
    /// False when the datagram was refused (TIMEOUT raised, no SEND_OK).
    bool sendDataToSocket(size_t i, const std::vector<uint8_t>& data);
    /// Push a TCP socket's pendingTx tail into the host socket; called on
    /// every poll() until the queue drains. Kills the connection if the
    /// backlog passes 1 MiB (the peer has stalled for good).
    void flushPendingTx(size_t i);
    void sendDataMacRaw(const std::vector<uint8_t>& data);
    void sendDataIpRaw(size_t i, const std::vector<uint8_t>& payload);

    // Register decode ([D] AppleWin `Uthernet2.cpp:1104-1354` @ d3c98bae).
    uint8_t readSocketRegister(uint16_t address);
    /// The common IR register — DERIVED from the four Sn_IR bytes, never
    /// stored ([B] W5100 data sheet v1.2.8 § 4.1 "IR" pp. 22-23: IR(0)-IR(3)
    /// clear when Sn_IR clears).
    uint8_t interruptRegister() const;
    void    writeSocketRegister(uint16_t address, uint8_t value);
    void    writeCommonRegister(uint16_t address, uint8_t value);
    void    autoIncrement();

    // Virtual DNS + ARP ([D] AppleWin `Uthernet2.cpp:1012-1037`, `:1487-1525` @ d3c98bae).
    void resolveDns(size_t i);
    void macForAddress(uint32_t ipv4, MacAddress& out);

    /// Virtual DNS, injected by setNameResolver; null: no resolver.
    std::unique_ptr<W5100Resolver> resolver_;
    void drainPendingDns();

    std::vector<uint8_t>              memory_;
    std::array<Socket, kSocketCount>  sockets_{};
    uint8_t                           modeRegister_ = 0;
    uint16_t                          dataAddress_  = 0;
    bool                              virtualDns_   = true;
    bool                              allowLoopback_ = false;
    /// The defaults until the owner says (AiControlServer 6503, SuperSerialCard
    /// 6502, SpTcpTransport 1985 — kDefaultPort each).
    std::vector<uint16_t>             ownListenerPorts_{ 6503, 6502, 1985 };
    NetworkBackend*                   backend_      = nullptr;

    /// The real card has no ARP cache — this one exists purely so an
    /// IPRAW send does not re-resolve on every packet.
    std::map<uint32_t, MacAddress> arpCache_;


    uint64_t bytesSent_     = 0;
    uint64_t bytesReceived_ = 0;

    /// Refusals already logged since the last chip reset, one bit per
    /// WarnCause. Every refused command is answered on the CPU thread under
    /// stateMutex, and a guest retry loop — CONNECT or SEND to a fenced
    /// address, OPEN on a port it may not claim, a name that will not resolve
    /// — paid one unbuffered log write per lap, tens of thousands a second.
    /// Socket::listenWarned's rule, chip-wide: the reason is said once, later
    /// repeats are silent, and the guest-visible answer is unchanged. A
    /// fenced destination is keyed on the operation AND the reason, so a first
    /// refusal of 0.0.0.0 (the "DNS failed" marker) does not hide a later one
    /// of 127.0.0.1, whose line carries the opt-in the user needs. Cleared
    /// only by a power cycle or a Ctrl-Reset (reset(true)), never by the MR
    /// RST soft reset: every driver writes MR RST when it initialises the
    /// card, so a program that re-initialises on each failed connect would
    /// otherwise bring the flood straight back. Host-side only, never in the
    /// session record.
    static constexpr unsigned kRefusalReasons = 5;   // checkDestination's kinds
    enum WarnCause : unsigned {
        kWarnLocalPort, kWarnHostConnect, kWarnDnsName, kWarnDnsFailed,
        kWarnNoResolver, kWarnDnsDisabled, kWarnNoSockets,       // per OPEN
        kWarnConnectRefused,                                      // + reason
        kWarnDatagramRefused = kWarnConnectRefused + kRefusalReasons  // + reason
    };
    static_assert(kWarnDatagramRefused + kRefusalReasons <= 32,
                  "warnedCauses_ holds one bit per cause");
    uint32_t warnedCauses_ = 0;
    bool firstWarning(WarnCause cause)
    {
        const uint32_t bit = 1u << cause;
        const bool first = (warnedCauses_ & bit) == 0;
        warnedCauses_ |= bit;
        return first;
    }
    static constexpr const char* kSaidOnce = " (said once until the card is reset)";
};

} // namespace pom2

#endif // POM2_W5100_DEVICE_H
