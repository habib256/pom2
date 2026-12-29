// POM2 — GPL-3.0-or-later
//
// SessionCardsNet — sessions for the cards wired to the outside world:
// kinds 42 Uthernet I (CS8900A), 43 Uthernet II (W5100) and 44 FujiNet
// relay, and the session form of the Super Serial Card (serial kind 7,
// SessionIIc.cpp). docs/session-format.md § "The cable is unplugged".
//
// ── The cable is unplugged at restore (owner's ruling, 2026-11-29) ──────────
// The card's bus-visible state round-trips. The host side of its cable — TCP
// connections and listening sockets, the NAT's flows and DHCP lease, a telnet
// peer, a VSDrive host, the FujiNet relay — is NOT in a session and is never
// put back as though nothing had happened. A loaded card is what the guest
// would find had the cable been pulled at the save and plugged back in at the
// load, and "pulled" is what each device ALREADY shows when its link goes:
// nothing here invents a register value.
//
// The transform is applied at CAPTURE, so the file is exactly the machine a
// load gives: a recapture after a load is byte-identical, and a record that
// claims a state no unplugged card can be in (a W5100 socket still
// ESTABLISHED, to 127.0.0.1 or anywhere) is refused outright.
//
// ── Threads ─────────────────────────────────────────────────────────────────
// Capture and restore run under stateMutex, the lock every register access of
// these cards runs under (the CPU thread). The W5100's and the NAT's only
// other threads are detached DNS lookups that post to mailboxes drained on the
// CPU thread, and the Ethernet backends are polled there, so nothing else
// touches chip state. The SSC's transport worker does — it delivers bytes and
// connection edges under the card's own `bufferMtx` — so its capture reads
// the registers, the RX ring and the edge state in ONE hold of that mutex.
// The FujiNet's worker only acquires peers and enumerates; every SmartPort
// call is a whole round trip inside one bus write. A capture opens, closes,
// joins and waits on nothing. A restore closes the replaced card's host
// sockets (non-blocking, as the rewind loader always has) and the W5100
// reopens what a guest would have open lazily, from its own register path.

#include "SessionCards.h"

#include "ByteIO.h"
#include "Cs8900aDevice.h"
#include "EmulationController.h"
#include "FujiNetCard.h"
#include "FujiNetCardFactory.h"
#include "Memory.h"
#include "NetworkBackend.h"
#include "SuperSerialCard.h"
#include "SuperSerialTcpTransport.h"
#include "SuperSerialTransport.h"   // the complete type: a unique_ptr of it is destroyed here
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "W5100Device.h"
#include "W5100HostSockets.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <deque>
#include <string>

namespace pom2 {
namespace {
using Card = SessionArchive::Card;
using Blob = std::vector<uint8_t>;

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

// ── W5100 ───────────────────────────────────────────────────────────────────
// What a socket shows once its cable has been pulled and plugged back in.
//
// A socket with NO peer goes on: SOCK_CLOSED, SOCK_INIT and SOCK_LISTEN wait
// for the guest or for a peer, SOCK_UDP has no connection to lose, and
// SOCK_IPRAW / SOCK_MACRAW carry frames through the backend the host attaches.
//
// A socket WITH one (SYN_SENT, ESTABLISHED, CLOSE_WAIT, and the FIN_WAIT /
// LAST_ACK POM2 shows while a DISCON drains) loses it the way the chip says a
// connection is lost when the far end stops answering:
//   [B] WIZnet W5100 datasheet v1.1.6 § 5.2.1.1 SERVER mode, "ESTABLISHED :
//       Timeout" (p. 46): "In case that connection is closed due to the error
//       of remote peer during data receiving or connection closing process,
//       data transmission can not be normally processed. At this time Timeout
//       occurs after some time" — then `Sn_IR(TIMEOUT) == 1` / `Sn_SR ==
//       SOCK_CLOSED`; § 5.2.1.2 CLIENT mode, "Timeout" (p. 48), the same for a
//       connect nobody answers. Sn_IR bit 3 (p. 27): "set as '1' if Timeout
//       occurs during connection establishment or termination and data
//       transmission"; Sn_SR SOCK_CLOSED (p. 28): shown when "Timeout
//       interrupt is asserted".
//   POM2 already answers a refused or dead connect, and a DISCON whose tail
//   could not be delivered, with exactly that pair (W5100Device.cpp,
//   connectSocket / poll / flushPendingTx).
//   [B] W5100 datasheet v1.2.8 (WIZnet, 2019) RTR p. 23, RCR p. 24 —
//       "Re-transmission will occur if there is no response from the remote
//       peer to the commands of CONNECT, DISCON, CLOSE, SEND, SEND_MAC and
//       SEND_KEEP", and TIMEOUT only once retransmissions pass RCR (default
//       8 × RTR 200 ms); the common registers hold no link status (only the
//       LINKLED pin, § 1.6 p. 13). So an idle socket cannot notice a pulled cable.
//   [F] An IDLE ESTABLISHED socket on a real chip with its cable out would
//       show nothing until its next transmission timed out (v1.1.6 has no
//       keep-alive timer register, only the driver's own SEND_KEEP command,
//       p. 27); POM2 reports the timeout at the load,
//       because the peer the host socket stood for is gone for good. Settled
//       by: pulling a real Uthernet II's cable under an idle connection, then
//       reading Sn_SR before and after a SEND.
// The RX ring is NOT emptied: bytes the chip received before the cable went
// are in its buffer memory, and the guest reads them on (Sn_RX_RSR still
// counts them on a CLOSED socket, as after the error arm of POM2's own
// receive path for a reset connection, whose clearSocket leaves the ring
// alone). [F] Whether a real W5100 still reports
// RSR after TCPto is not documented; the next OPEN zeroes it either way. A
// weak counter-reading: [B] W5100 datasheet v1.2.8 Sn_SR p. 30 says that in
// SOCK_CLOSED "all resources for the connection is released", which could
// mean RSR → 0. Settled by: the same capture, reading Sn_RX_RSR after the
// timeout.
// Sn_IR is kept, as chip state the guest has not acknowledged.
bool w5100SessionStatus(uint8_t status)
{
    switch (status) {
    case kW5100SnSrClosed: case kW5100SnSrInit: case kW5100SnSrListen:
    case kW5100SnSrUdp: case kW5100SnSrIpRaw: case kW5100SnSrMacRaw:
        return true;
    default:
        return false;
    }
}
constexpr uint8_t kW5100SnIrDefined = 0x1F;   // SEND_OK..CON, [B] data sheet v1.2.8 pp. 28-29
constexpr size_t kSessionPtimer = 7 + kW5100Ptimer;  // magic, MR, indirect address

// ── CS8900A ─────────────────────────────────────────────────────────────────
// The rewind blob's v2 length (Cs8900aDevice.cpp, loadSnapshotState:
// kExpectedV1 + the two RxMISS counters). Version 3 appends the ISQ
// staged-frame flag, the byte a v2 session record wrote right after its blob:
// the two records are the same bytes, the blob's version aside.
constexpr size_t kCs8900aBlobV2Bytes =
    4 + 2 + 6 + 8 + Cs8900aDevice::kIoRegisterCount + Cs8900aDevice::kPacketPageSize +
    2 + 2 + 1 + 12 + 1 + 1 + 2 + 24 + 16;
} // namespace

// ═══ W5100Device (kind 43) ══════════════════════════════════════════════════

void W5100Device::appendSessionState(std::vector<uint8_t>& out) const
{
    // W5S 1 used zero as the virtual DNS marker. Only a guest-written
    // zero needs the second encoding. W5S 3 keeps PTIMER verbatim and
    // permits a 16-bit write counter beyond the physical ring.
    uint8_t version = mem(kW5100Ptimer) == 0 ? 2 : 1;
    for (const Socket& s : sockets_)
        if (s.receiveSize && s.rxWrite >= s.receiveSize) version = 3;
    const uint8_t magic[4] = { 'W', '5', 'S', version };
    out.insert(out.end(), magic, magic + 4);
    out.push_back(modeRegister_);
    byteio::putU16(out, dataAddress_);
    // The regions of [B] data sheet v1.2.8 § 2 p. 14, as the rewind blob takes them.
    out.insert(out.end(), memory_.begin(), memory_.begin() + (kW5100Uport1 + 1));
    out.insert(out.end(), memory_.begin() + kW5100S0Base, memory_.begin() + (kW5100S3Max + 1));
    out.insert(out.end(), memory_.begin() + kW5100TxBase, memory_.end());
    for (const Socket& s : sockets_) {
        uint8_t status = s.status, irq = s.interrupt;
        if (!w5100SessionStatus(status)) {      // its peer is gone: see above
            status = kW5100SnSrClosed;
            irq = static_cast<uint8_t>(irq | kW5100SnIrTimeout);
        }
        byteio::putU16(out, s.rxWrite);
        byteio::putU16(out, s.rxSize);
        out.push_back(status);
        out.push_back(irq);
    }
}

bool W5100Device::loadSessionState(const uint8_t* data, std::size_t len)
{
    if (!data || len != kSessionStateBytes || std::memcmp(data, "W5S", 3) != 0) return false;
    if (data[3] != 1 && data[3] != 3 && (data[3] != 2 || data[kSessionPtimer] != 0)) return false;
    const uint8_t mode = data[4];
    // MR bit 7 is the soft reset: it resets the chip and is never stored.
    if (mode & kW5100MrRst) return false;
    const size_t sockets = len - kSocketCount * 6;
    for (size_t i = 0; i < kSocketCount; ++i) {
        const uint8_t status = data[sockets + i * 6 + 4];
        const uint8_t irq    = data[sockets + i * 6 + 5];
        // MACRAW is socket 0's alone ([B] data sheet v1.2.8 Sn_MR p. 27, and openSocket).
        if (!w5100SessionStatus(status) || (status == kW5100SnSrMacRaw && i != 0) ||
            (irq & ~kW5100SnIrDefined))
            return false;
    }
    // No host socket survives: the replaced card's are closed here, as the
    // rewind loader closes them, and reattachSessionSockets opens new ones.
    for (size_t i = 0; i < kSocketCount; ++i) clearSocket(i);
    size_t p = 5;
    modeRegister_ = mode;
    dataAddress_  = le16(data + p); p += 2;
    constexpr size_t kCommon = kW5100Uport1 + 1;
    constexpr size_t kSocketRegs = kW5100S3Max + 1 - kW5100S0Base;
    constexpr size_t kBuffers = kW5100MemSize - kW5100TxBase;
    std::memcpy(memory_.data(), data + p, kCommon);                   p += kCommon;
    if (data[3] == 1 && !mem(kW5100Ptimer)) setMem(kW5100Ptimer, 0x28);
    std::memcpy(memory_.data() + kW5100S0Base, data + p, kSocketRegs); p += kSocketRegs;
    std::memcpy(memory_.data() + kW5100TxBase, data + p, kBuffers);    p += kBuffers;
    // Geometry is derived from the registers just restored, as on a rewind.
    setRxSizes(memory_[kW5100Rmsr]);
    setTxSizes(memory_[kW5100Tmsr]);
    bool wideCursor = false;
    for (size_t i = 0; i < kSocketCount; ++i, p += 6) {
        Socket& s = sockets_[i];
        const uint16_t cursor = le16(data + p), staged = le16(data + p + 2);
        if (staged > s.receiveSize || (!s.receiveSize && cursor)) return false;
        if (s.receiveSize && cursor >= s.receiveSize) wideCursor = true;
        s.rxWrite = cursor;
        s.rxSize  = staged;
        setSocketStatus(i, data[p + 4]);
        s.interrupt = data[p + 5];
    }
    if (wideCursor != (data[3] == 3)) return false;
    arpCache_.clear();
    reattachPending_ = true;
    return true;
}

void UthernetIICard::appendSessionState(std::vector<uint8_t>& out) const
{
    chip_.appendSessionState(out);
    byteio::putU16(out, static_cast<uint16_t>(cyclesSincePoll_));
}

bool UthernetIICard::loadSessionState(const uint8_t* data, std::size_t len)
{
    if (!data || len != W5100Device::kSessionStateBytes + 2) return false;
    const uint16_t phase = le16(data + len - 2);
    if (phase >= kPollIntervalCycles || !chip_.loadSessionState(data, len - 2)) return false;
    cyclesSincePoll_ = phase;
    // IMR and Sn_IR are in the record already (the common registers, the
    // socket table): the slot /IRQ is the level they give, a connection the
    // save wrote as TIMEOUT included, and the guest's acknowledgement
    // releases it as on a running card. Nothing new in the record.
    updateIrq();
    return true;
}

// ═══ Cs8900aDevice (kind 42) ════════════════════════════════════════════════
//
// The chip as the cable leaves it: [B] DS271F5 §1.1.2 p.8 / §4.1.1 p.41: a
// 4-Kbyte PacketPage that holds the registers and the frames ([F] the exact
// receive capacity is not stated), so frames already taken off the wire
// stay readable after the cable goes. The queue (`kMaxFrameQueueBytes` bounds
// it to that memory) is saved, with the staged frame, the ISQ latch and a
// transmit half pushed. A transmit completed after the load goes to the
// backend the host has attached then.
//
// LineST (PacketPage $0134) needs nothing here: the chip derives it at each
// read from the backend attached at that moment (`Cs8900aDevice::lineStatus`,
// [B] DS271PP4 § 4.4.17), so a restored card reads "link failed" until the
// host attaches a backend that moves frames, then LinkOK again — the cable
// out, then back in.

void Cs8900aDevice::appendSessionState(std::vector<uint8_t>& out) const
{
    const uint8_t magic[4] = { 'C', '8', 'S', 1 };
    out.insert(out.end(), magic, magic + 4);
    appendSnapshotState(out);   // v3/v4 end with the ISQ flags
    byteio::putU16(out, static_cast<uint16_t>(frameQueue_.size()));
    for (const QueuedFrame& f : frameQueue_) {
        byteio::putU16(out, static_cast<uint16_t>(f.bytes.size()));
        // Legacy C8S used the saved RxCTL. Only a queued unicast hash
        // hit spanning an IAHashA change needs an override.
        const bool flip = f.hashedUnicast() && f.iaHash != recvHashFilter_;
        out.push_back(static_cast<uint8_t>((f.hashed ? 0x01 : 0) | (f.correctMac ? 0x02 : 0) |
                                           (f.broadcast ? 0x04 : 0) | (f.multicast ? 0x08 : 0) |
                                           (f.bufferCrc ? 0x10 : 0) | (flip ? 0x20 : 0) |
                                           (f.withFcs ? 0x80 : 0)));
        out.push_back(static_cast<uint8_t>(f.hashIndex));
        out.insert(out.end(), f.bytes.begin(), f.bytes.end());
    }
}

bool Cs8900aDevice::loadSessionState(const uint8_t* data, std::size_t len)
{
    if (!data || len < 4 + kCs8900aBlobV2Bytes + 3 || std::memcmp(data, "C8S\x01", 4) != 0) return false;
    const uint8_t* chip = data + 4;
    // The rewind blob's own tag (kSnapMagic 0x38393041, stored A 0 9 8) and
    // version. The ISQ byte follows the v2 blob and ends v3 and v4.
    const uint16_t version = le16(chip + 4);
    if (std::memcmp(chip, "A098", 4) != 0 || version < 2 || version > 4) return false;
    size_t p = 4 + kCs8900aBlobV2Bytes;
    const uint8_t reports = data[p++];
    const bool isq = (reports & 1) != 0;
    const size_t count = le16(data + p); p += 2;
    if (version == 4 ? (reports > 7 || reports < 2) : reports > 1) return false;
    std::deque<QueuedFrame> frames;
    size_t bytes = 0;
    for (size_t k = 0; k < count; ++k) {
        if (len - p < 4) return false;
        const size_t n = le16(data + p);
        const uint8_t flags = data[p + 2], hash = data[p + 3];
        p += 4;
        // Each a frame the backend could have handed over, all of them within
        // the chip's buffer memory (pumpBackend's own bounds).
        if (n == 0 || n > static_cast<size_t>(kMaxEthFrame) || (flags & 0x40) || hash > 0x3F ||
            len - p < n || (bytes += n) > kMaxFrameQueueBytes)
            return false;
        QueuedFrame f;
        f.withFcs = (flags & 0x80) != 0;
        if (f.withFcs && n < 8) return false;
        f.bytes.assign(data + p, data + p + n);
        f.hashed     = (flags & 0x01) != 0;
        f.correctMac = (flags & 0x02) != 0;
        f.broadcast  = (flags & 0x04) != 0;
        f.multicast  = (flags & 0x08) != 0;
        f.bufferCrc  = (flags & 0x10) != 0;
        f.iaHash     = (flags & 0x20) != 0;  // relative to RxCTL until the chip is loaded
        if (f.iaHash && (!f.hashedUnicast() || n < (f.withFcs ? 10u : 6u) || (f.bytes[0] & 1))) return false;
        f.hashIndex = hash;
        frames.push_back(std::move(f));
        p += n;
    }
    if (p != len) return false;
    loadSnapshotState(chip, kCs8900aBlobV2Bytes + (version >= 3 ? 1 : 0));
    // What the rewind loader takes on trust: the RxEvent half-read mask is two
    // bits, the decoded filter is CC_RXCTL's (decodeReceiveControl), and the
    // ISQ can only have staged the frame that is staged.
    const uint16_t rx = recvControl_;
    if (rxEventReadMask_ < 0 || rxEventReadMask_ > 3 ||
        recvBroadcast_ != ((rx & 0x0800) != 0) || recvMac_ != ((rx & 0x0400) != 0) ||
        recvMulticast_ != ((rx & 0x0200) != 0) || recvCorrect_ != ((rx & 0x0100) != 0) ||
        recvPromiscuous_ != ((rx & 0x0080) != 0) || recvHashFilter_ != ((rx & 0x0040) != 0) ||
        (isq && rxState_ == 0))
        return false;
    for (auto& f : frames)
        if (f.hashedUnicast()) f.iaHash = f.iaHash != recvHashFilter_;
    frameQueue_ = std::move(frames);
    queueBytes_ = bytes;
    isqStagedFrame_ = isq;
    return true;
}

void UthernetCard::appendSessionState(std::vector<uint8_t>& out) const
{
    chip_.appendSessionState(out);
    byteio::putU16(out, static_cast<uint16_t>(cyclesSincePoll_));
}

bool UthernetCard::loadSessionState(const uint8_t* data, std::size_t len)
{
    if (!data || len < 2) return false;
    const uint16_t phase = le16(data + len - 2);
    if (phase >= kPollIntervalCycles || !chip_.loadSessionState(data, len - 2)) return false;
    cyclesSincePoll_ = phase;
    return true;
}

// ═══ FujiNetCard (kind 44) ══════════════════════════════════════════════════
//
// What a dropped SLIP link already gives the guest is the answer while the
// cable is out: with no peer, FujiNetCard's statusFor / handleProDosCall
// reply $28 (kSpNoDevice, FujiNetLink.h: "no device connected"), so a bus
// scan ends cleanly instead of reporting broken hardware, and the relay's
// devices answer again once a transport reconnects and re-enumerates them.
// [F] What a real FujiNet's Apple II side shows while its link is down was
// not measured; this is POM2's own dropped-link answer, reused, not a new
// one. The built-in N:'s channel is the far end's state: it is closed, so its
// STATUS reads "not connected" and a guest polling it ends its fetch, as when
// a server drops. No SmartPort packet can be in flight at a capture: every
// call is a whole round trip inside one bus write (FujiNetCard.h).

void FujiNetCard::appendSessionState(std::vector<uint8_t>& out) const
{
    const uint8_t form[4] = { 'F', 'N', 'S', 1 };
    out.insert(out.end(), form, form + 4);
}

bool FujiNetCard::loadSessionState(const uint8_t* data, std::size_t len)
{
    if (!data || len != 4 || std::memcmp(data, "FNS\x01", 4) != 0) return false;
    net_->close();
    // As a rewind does: no answer to a request of the replaced timeline can
    // be taken for the next one. Not notifyGuestReset(): that sends control
    // code $00 to the relay's devices, host output a load must not cause.
    link().resync();
    return true;
}
} // namespace pom2

// ═══ SuperSerialCard (serial kind 7) ════════════════════════════════════════
//
// Pulling the cable is a connection edge: onTransportDisconnected's (the
// edge a telnet hang-up or a VSDrive host going away already raises), with
// its DCD/DSR and TDRE interrupt sources per the cable, the tied lines and
// the printer tap — connectionEdgeSourcesLocked, the one rule for both. The
// live DCD/DSR after the load follow the cable with no peer. An interrupt
// already holding the previous pair gets read first ([B] W65C51N p. 10).
// For pin levels see the SSC manual p. 48 and docs/printer-detection.md
// § 5. [B] WDC W65C51N data
// sheet (March 18, 2024), introduction: the receive shift register moves
// each word into the RDR, "thus providing one byte of data buffering". So a
// byte waiting in RDR is the chip's and is kept; what POM2's host ring held
// behind it was still on the wire. The transmit ring is bytes the guest was
// already told went out (TDRE): they went out on the pulled cable.

void SuperSerialCard::appendSessionState(std::vector<uint8_t>& out) const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    const size_t start = out.size();
    appendSnapshotStateLocked(out);
    // Byte 13 is the IRQ source mask (appendSnapshotStateLocked's layout).
    if (prevConnected_)
        out[start + 13] = static_cast<uint8_t>(out[start + 13] | connectionEdgeSourcesLocked(false));
    else if (heldLineStatus_ == lineStatusBits(inputLinesLocked())) {
        // Keep ordinary sessions byte-compatible when the levels are
        // implicit. An explicit sample from a loaded record keeps bit 7
        // so the session validator can reproduce its bytes exactly.
        out[start + 13] &= ~(kLineSampleValid | SR_DCD | SR_DSR);
    }
    if (!rxBuf.empty()) {
        out.push_back(1);
        out.push_back(rxBuf.front());
    }
}

bool SuperSerialCard::loadSessionState(const uint8_t* data, std::size_t len)
{
    // The loader clamps its masks but trusts the derived word width ([10]).
    if (!data || !(len == 17 || (len == 19 && data[17] == 1)) ||
        std::memcmp(data, "SSC1", 4) != 0 || data[10] < 5 || data[10] > 8)
        return false;
    {
        std::lock_guard<std::mutex> lk(bufferMtx);
        rxBuf.clear();
        if (len == 19) rxBuf.push_back(data[18]);
        clearTxLocked();
        txPendingCr_ = false;
    }
    loadSnapshotState(data, 17);
    return true;
}

namespace pom2 {

bool isNetSessionKind(SessionArchive::Card kind)
{
    return kind == Card::UthernetI || kind == Card::UthernetII || kind == Card::FujiNet;
}

bool describeNetSessionCard(SlotPeripheral* card, SessionArchive::Slot& r)
{
    // Identity = version 1, then what rebuilds the card: the Uthernet I's
    // configured address, the one it takes back at every power cycle
    // (UthernetCard::onPowerCycle). The transports, the backend, the
    // loopback fence and the virtual-DNS extension are the HOST's settings:
    // a session loaded on another computer uses that computer's.
    if (auto* u1 = dynamic_cast<UthernetCard*>(card)) {
        r.kind = Card::UthernetI;
        r.identity = {1};
        const auto& mac = u1->configuredMacAddress();
        r.identity.insert(r.identity.end(), mac.begin(), mac.end());
    } else if (dynamic_cast<UthernetIICard*>(card)) {
        r.kind = Card::UthernetII; r.identity = {1};
    } else if (dynamic_cast<FujiNetCard*>(card)) {
        r.kind = Card::FujiNet; r.identity = {1};
    } else {
        return false;
    }
    return true;
}

std::unique_ptr<SlotPeripheral> makeNetSessionCard(const SessionArchive::Slot& r, int slot, std::string& error)
{
    const auto& id = r.identity;
    switch (r.kind) {
    case Card::UthernetI:
        if (id.size() == 7 && id[0] == 1) {
            auto card = std::make_unique<UthernetCard>(slot);
            std::array<uint8_t, 6> mac{};
            std::copy(id.begin() + 1, id.end(), mac.begin());
            card->setMacAddress(mac);
            return card;
        }
        break;
    case Card::UthernetII:
        if (id == Blob{1}) return std::make_unique<UthernetIICard>(slot);
        break;
    case Card::FujiNet:
        // The production card (its SP-over-SLIP link, its built-in N:), with
        // the loopback fence closed until the host's settings say otherwise.
        if (id == Blob{1}) return makeFujiNetCard(slot, false);
        break;
    default:
        break;
    }
    error = "invalid session network card identity in slot " + std::to_string(slot);
    return {};
}

std::unique_ptr<SlotPeripheral> prepareNetSessionCard(const SessionArchive::Slot& r, int slot,
                                                      SlotPeripheral* /*live*/, std::string& error)
{
    auto card = makeNetSessionCard(r, slot, error);
    if (!card) return {};
    // Strict, canonical, on this detached card: nothing here opens a socket
    // (no factory, no backend, no transport is wired to it).
    bool ok = false;
    Blob canonical;
    if (auto* u1 = dynamic_cast<UthernetCard*>(card.get())) {
        if ((ok = u1->loadSessionState(r.state.data(), r.state.size()))) u1->appendSessionState(canonical);
        // A session saved before 2026-12-22 holds the chip's v2 blob: the same
        // bytes as the v3 one written now, its version (byte 8) aside.
        if (ok && r.state[8] == 2) canonical[8] = 2;
    } else if (auto* u2 = dynamic_cast<UthernetIICard*>(card.get())) {
        if ((ok = u2->loadSessionState(r.state.data(), r.state.size()))) u2->appendSessionState(canonical);
        // The legacy DNS marker decodes to the stock reset value.
        if (ok && r.state[3] == 1 && !r.state[kSessionPtimer] && canonical[kSessionPtimer] == 0x28)
            canonical[kSessionPtimer] = 0;
    } else if (auto* fn = dynamic_cast<FujiNetCard*>(card.get())) {
        if ((ok = fn->loadSessionState(r.state.data(), r.state.size()))) fn->appendSessionState(canonical);
    }
    if (!ok || canonical != r.state) {
        error = "invalid session network card state in slot " + std::to_string(slot);
        return {};
    }
    return card;
}

void wireNetSessionCard(EmulationController& c, SlotPeripheral* card)
{
    // What every plug site gives these cards that is not a setting
    // (MainWindow_SlotConfig.cpp, pom2_headless.cpp). Settings — the
    // `ethernet_backend` choice, the loopback fence, virtual DNS, the FujiNet
    // transport, an SSC listener — are the desktop's to apply on top (its
    // session publish hook): here the backend is "none" and the fences are
    // closed, the defaults of a card no setting has touched. The W5100's
    // host sockets are given here (`uthernet_slirp_restricted` false) and
    // configureUthernetII takes them away again on a restricted host, before
    // the card's first access reopens the saved sockets.
    if (auto* u2 = dynamic_cast<UthernetIICard*>(card)) {
        setW5100HostAccess(u2->chip(), true);
        u2->setBackend(std::make_unique<NullNetworkBackend>());
    }
    if (auto* u1 = dynamic_cast<UthernetCard*>(card))
        u1->setBackend(std::make_unique<NullNetworkBackend>());
    if (auto* fn = dynamic_cast<FujiNetCard*>(card)) {
        fn->setMemory(&c.memory());
        fn->setCpu(&c.cpu());
    }
    if (auto* ssc = dynamic_cast<SuperSerialCard*>(card)) {
        // The telnet-to-keyboard bridge (pasteKeyStream, not pasteText: a
        // terminal's control bytes must arrive) and a transport that opens
        // nothing until started — a restored card used to come back with
        // neither, and its "Start listener" could never work.
        ssc->setKeyboardSink([&mem = c.memory()](uint8_t b) {
            const char buf[1] = { static_cast<char>(b) };
            mem.pasteKeyStream(buf, 1);
        });
        ssc->setTransport(makeSuperSerialTcpTransport(*ssc, ssc->getSlot()));
    }
}

bool captureNetSessionCard(SlotPeripheral* card, std::vector<uint8_t>& out)
{
    if (auto* u1 = dynamic_cast<UthernetCard*>(card)) { u1->appendSessionState(out); return true; }
    if (auto* u2 = dynamic_cast<UthernetIICard*>(card)) { u2->appendSessionState(out); return true; }
    if (auto* fn = dynamic_cast<FujiNetCard*>(card)) { fn->appendSessionState(out); return true; }
    if (auto* ssc = dynamic_cast<SuperSerialCard*>(card)) { ssc->appendSessionState(out); return true; }
    return false;
}

bool applyNetSessionCard(SlotPeripheral* live, SlotPeripheral* prepared)
{
    // `prepared` was validated; its canonical state goes onto the live card,
    // whose host wiring (backend, transport, factory) stays the host's.
    Blob state;
    if (auto* u1 = dynamic_cast<UthernetCard*>(live)) {
        auto* source = dynamic_cast<UthernetCard*>(prepared);
        if (!source) return false;
        source->appendSessionState(state);
        (void)u1->loadSessionState(state.data(), state.size());
        return true;
    }
    if (auto* u2 = dynamic_cast<UthernetIICard*>(live)) {
        auto* source = dynamic_cast<UthernetIICard*>(prepared);
        if (!source) return false;
        source->appendSessionState(state);
        (void)u2->loadSessionState(state.data(), state.size());
        return true;
    }
    if (auto* fn = dynamic_cast<FujiNetCard*>(live)) {
        auto* source = dynamic_cast<FujiNetCard*>(prepared);
        if (!source) return false;
        source->appendSessionState(state);
        (void)fn->loadSessionState(state.data(), state.size());
        return true;
    }
    if (auto* ssc = dynamic_cast<SuperSerialCard*>(live)) {
        auto* source = dynamic_cast<SuperSerialCard*>(prepared);
        if (!source) return false;
        source->appendSessionState(state);
        (void)ssc->loadSessionState(state.data(), state.size());
        return true;
    }
    return false;
}

bool prepareSerialSessionState(::SuperSerialCard& validator, const std::vector<uint8_t>& state,
                               std::string& error)
{
    Blob canonical;
    if (validator.loadSessionState(state.data(), state.size())) validator.appendSessionState(canonical);
    if (canonical.empty() || canonical != state) {
        error = "invalid session serial register state"; return false;
    }
    return true;
}

} // namespace pom2
