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

// W5100Device — see the header for the chip overview and why the TCP/UDP
// paths map onto host sockets. Reference: AppleWin `source/Uthernet2.cpp`
// (GPL-2.0+, Andrea Odetti) + WIZnet W5100 datasheet v1.2.8. [D] AppleWin line
// numbers @ d3c98bae (master, 2026-11-29; the file unchanged since 3e8054b462).

#include "W5100Device.h"

#include "W5100Resolver.h"
#include "Pom2Build.h"

#include "Logger.h"

#include <algorithm>
#include <cstring>

// Byte-order helpers only. The host socket API itself is reached through the
// injected W5100SocketFactory — this device does not include it, and the
// configure-time layer guard enforces that.
#include "NetworkValues.h"

#if POM2_HAS_SOCKETS
// Under Emscripten there is no usable BSD-socket API, so the TCP/UDP paths
// compile out and those socket modes stay CLOSED — the register model, the
// RX/TX rings and MACRAW/IPRAW (which go through the NetworkBackend, not
// through sockets) are unaffected. Same treatment SuperSerialCard gives its
// telnet listener.
#include <chrono>
#endif

namespace pom2 {
namespace {

constexpr uint32_t kSnapMagic   = 0x30303135;  // '5100'
constexpr uint16_t kSnapVersion = 1;

/// Dest MAC + source MAC + EtherType.
constexpr int kEthMinimumSize = 6 + 6 + 2;

#if POM2_HAS_SOCKETS
/// Scratch size for one recvfrom on a TCP/UDP socket. Deliberately the
/// whole 8 KB RX region rather than an MTU: a single socket may own all of
/// it (RMSR $FF), and a datagram is read WHOLE or not at all. Sizing it
/// this way also makes truncation unstageable by construction — a datagram
/// long enough to fill this buffer cannot pass ringHasRoomFor(), whose
/// ceiling is the same 8 KB minus the in-band header, so a truncated read
/// is always dropped instead of being stamped with a wrong length.
constexpr size_t kMaxDatagram = kW5100MemSize - kW5100RxBase;   // 8 KB
#endif

uint8_t indexByte(uint16_t value, unsigned shift)
{
    return static_cast<uint8_t>((value >> shift) & 0xFF);
}

/// How many bytes the guest has staged between Sn_TX_RD and Sn_TX_WR.
///
/// [B] W5100 v1.2.8 §4.2 Sn_TX_WR p. 34, Sn_RX_RD p. 36 (text layer).
/// The pointers are free-running 16-bit counters. Only physical offsets
/// need masking. With the WIZnet driver's unmasked difference, a full ring
/// reads `size` even though both masked pointers coincide.
///
/// [E] Tolerated: a driver writing back `(wr + len) & (size - 1)`; none known.
/// After wrap, rd = $07C0 and wr = $0064 give $F8A4 unmasked. Clamping
/// sent a whole 2048-byte ring for 164 staged bytes, leaving Sn_TX_FSR
/// at zero and stalling the guest. Keep any possible count and use the
/// modulo difference only when the unmasked count exceeds the ring.
uint16_t stagedTxBytes(uint16_t rd, uint16_t wr, uint16_t size)
{
    const uint16_t unmasked = static_cast<uint16_t>(wr - rd);
    if (unmasked <= size) return unmasked;

    const uint16_t mask = static_cast<uint16_t>(size - 1);
    return static_cast<uint16_t>(
        (static_cast<uint16_t>(wr - rd)) & mask);
}

// ── Virtual-DNS name hygiene (POM2, not the datasheet) ────────────────
//
// The hostname the guest stages at socket offset $2A-$FF is RAW GUEST BYTES,
// and until this check they went straight to the host's getaddrinfo() and, on
// failure, straight into the log. Two problems in one:
//
//   * every lookup is a DNS query the host resolver sends out, so a guest can
//     spell anything it likes into a name and watch it leave the machine —
//     `<32-hex-bytes>.attacker.example` is an exfiltration channel with a
//     resolver doing the transmitting. Rate-limiting (W5100NameResolver) bounds
//     the bandwidth; this bounds what can be spelled.
//   * control bytes reach the log through the failure message. A log line is
//     read in a terminal.
//
// The grammar is the one a hostname is allowed to be (RFC 1123 §2.1 as
// amended by RFC 952): letters, digits, '-' and '.', labels of 1-63 octets,
// 253 octets total. Anything else is not a name that could have resolved, so
// refusing it costs the guest nothing.
constexpr std::size_t kMaxHostname = 253;
constexpr std::size_t kMaxLabel    = 63;

bool isValidHostname(const std::string& name)
{
    if (name.empty() || name.size() > kMaxHostname) return false;

    std::size_t label = 0;
    for (const char c : name) {
        if (c == '.') {
            if (label == 0) return false;      // empty label / leading dot
            label = 0;
            continue;
        }
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-';
        if (!ok) return false;
        if (++label > kMaxLabel) return false;
    }
    return label != 0;                         // no trailing dot
}

#if POM2_HAS_SOCKETS
// ── Destination policy (POM2, not the datasheet) ──────────────────────
//
// The W5100's TCP and UDP sockets are HOST sockets. That is the feature — it
// is why the Uthernet II works with no libslirp and no privileges — and it is
// also the one place where guest software reaches past the emulated machine.
// A program on the emulated Apple II can write any 32-bit address into Sn_DIPR
// and CONNECT, and until this gate existed the only address refused was
// 0.0.0.0. 127.0.0.1 was therefore reachable, and POM2's own AI control server
// listens there and treats a loopback client with no Origin header as native:
// /mem, /cpu, /keyboard, /reset, /snapshot/save and /disk (mount any file under
// the cwd and read it back through the emulated Disk II) were all one CONNECT
// away from a guest program.
//
// RFC 1918 stays allowed — a LAN peer is a legitimate destination and the whole
// point of a period IRC or FTP client — so the block list is only the addresses
// that cannot mean anything to an Apple II program:
//
//   127.0.0.0/8      the HOST's own services (the escape route above)
//   0.0.0.0/8        "this network"; connect(INADDR_ANY) reaches 127.0.0.1
//   169.254.0.0/16   link-local, incl. the cloud metadata neighbours
//   100.100.100.200  Alibaba's metadata service ([B] alibabacloud.com/help/
//                    en/ecs/user-guide/view-instance-metadata, read
//                    2026-12-22; only this /32 — 100.64/10 is CGNAT).
//   168.63.129.16    Azure's platform services ([B] source at the built-in
//                    NAT's routeDestination: one policy with it)
//   224.0.0.0/4      multicast, and 240/4 above it, the broadcast included
//
// The answer is the failure the chip itself produces for an unreachable
// destination: SOCK_CLOSED with TIMEOUT in Sn_IR ([B] data sheet v1.2.8 § 4.2 CONNECT p. 27,
// TIMEOUT p. 29, SOCK_CLOSED p. 30), which every W5100 driver already handles.
// `kind` numbers the reason (0-4, W5100Device::kRefusalReasons) for the log.
struct DestinationVerdict { bool allowed = true; const char* reason = ""; unsigned kind = 0; };

DestinationVerdict checkDestination(uint32_t addressNetworkOrder,
                                    bool allowLoopback)
{
    uint8_t o[4];
    std::memcpy(o, &addressNetworkOrder, 4);   // network order = a.b.c.d

    if (o[0] == 0)   return { false, "0.0.0.0/8 (unset destination)", 0 };
    if (o[0] == 127) {
        if (allowLoopback) return { true, "", 0 };
        return { false, "127.0.0.0/8 (the host's loopback; uthernet_allow_loopback opts in)", 1 };
    }
    if (o[0] == 169 && o[1] == 254) return { false, "169.254.0.0/16 (link-local)", 2 };
    if ((o[0] == 100 && o[1] == 100 && o[2] == 100 && o[3] == 200) || (o[0] == 168 && o[1] == 63 && o[2] == 129 && o[3] == 16))
        return { false, "100.100.100.200 or 168.63.129.16 (a cloud metadata or platform service)", 2 };
    if ((o[0] & 0xF0) == 0xE0)      return { false, "224.0.0.0/4 (multicast)", 3 };
    if ((o[0] & 0xF0) == 0xF0)      return { false, "240.0.0.0/4 (reserved)", 4 };
    return { true, "", 0 };   // kinds 0-4: W5100Device::kRefusalReasons
}

/// A dotted-quad for the log, built without reaching for inet_ntoa — this
/// file may not include the host socket API.
std::string dottedQuad(uint32_t addressNetworkOrder)
{
    uint8_t o[4];
    std::memcpy(o, &addressNetworkOrder, 4);
    return std::to_string(o[0]) + "." + std::to_string(o[1]) + "." +
           std::to_string(o[2]) + "." + std::to_string(o[3]);
}
#endif

// ── Local-port policy for Sn_PORT (POM2, not the datasheet) ───────────
//
// Sn_PORT is claimed on the host socket so unsolicited datagrams can reach the
// guest (a DHCP offer to port 68, an NTP or TFTP reply). That means the guest
// chooses a port on the HOST, on every interface — so it may not choose one
// that would let it stand in front of, or siphon from, something else on this
// machine.
bool localPortAllowed(uint16_t port, const std::vector<uint16_t>& ownPorts)
{
    // Privileged ports: an emulated Apple II has no business owning one, and
    // on a machine where POM2 can bind them it would be shadowing a real
    // service (53, 67/68 as a server, 123, 137-139…).
    if (port < 1024) return false;
    // POM2's own listeners, as CONFIGURED (setOwnListenerPorts; the defaults
    // alone until 2026-12-04, so a guest could LISTEN on a moved AI port).
    return std::find(ownPorts.begin(), ownPorts.end(), port) == ownPorts.end();
}

// ── IPv4 / Ethernet framing for IPRAW ─────────────────────────────────
// [D] AppleWin keeps these in `source/Tfe/IPRaw.cpp` @ d3c98bae; they are only needed by
// the IPRAW path so POM2 keeps them file-local to the chip that uses them.

#pragma pack(push, 1)
struct Ip4Header {
    uint8_t  ihlVersion;          // low nibble = IHL, high nibble = version
    uint8_t  tos;
    uint16_t len;
    uint16_t id;
    uint16_t flagsFragment;
    uint8_t  ttl;
    uint8_t  proto;
    uint16_t checksum;
    uint32_t sourceAddress;
    uint32_t destinationAddress;
};
struct Eth2Frame {
    uint8_t  destinationMac[6];
    uint8_t  sourceMac[6];
    uint16_t type;
};
#pragma pack(pop)

static_assert(sizeof(Ip4Header) == 20, "IPv4 header must be 20 bytes");
static_assert(sizeof(Eth2Frame) == 14, "Ethernet II header must be 14 bytes");

/// RFC 1071 Internet checksum.
uint16_t internetChecksum(const void* addr, int count)
{
    uint32_t sum = 0;
    const auto* p = static_cast<const uint8_t*>(addr);
    while (count > 1) {
        uint16_t word;
        std::memcpy(&word, p, 2);
        sum += word;
        p += 2;
        count -= 2;
    }
    if (count > 0) sum += *p;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return static_cast<uint16_t>(~sum);
}

/// Wrap an IP payload in IPv4 + Ethernet II headers. Mirrors AppleWin's
/// `createETH2Frame` ([D] `IPRaw.cpp:104-132` @ d3c98bae).
std::vector<uint8_t> createEth2Frame(const std::vector<uint8_t>& data,
                                     const MacAddress& sourceMac,
                                     const MacAddress& destinationMac,
                                     uint8_t ttl, uint8_t tos, uint8_t protocol,
                                     uint32_t sourceAddress,
                                     uint32_t destinationAddress)
{
    const size_t total = sizeof(Eth2Frame) + sizeof(Ip4Header) + data.size();
    std::vector<uint8_t> frame(total, 0);

    Eth2Frame eth{};
    std::memcpy(eth.destinationMac, destinationMac.b, 6);
    std::memcpy(eth.sourceMac,      sourceMac.b,      6);
    eth.type = pom2::hostToNet16(0x0800);
    std::memcpy(frame.data(), &eth, sizeof(eth));

    Ip4Header ip{};
    ip.ihlVersion = 0x45;   // version 4, IHL 5 (20 bytes, no options)
    ip.tos        = tos;
    ip.len = pom2::hostToNet16(
        static_cast<uint16_t>(sizeof(Ip4Header) + data.size()));
    ip.id            = 0;
    ip.flagsFragment = 0;
    ip.ttl           = ttl;
    ip.proto         = protocol;
    ip.checksum      = 0;
    ip.sourceAddress      = sourceAddress;
    ip.destinationAddress = destinationAddress;
    ip.checksum = internetChecksum(&ip, sizeof(ip));
    std::memcpy(frame.data() + sizeof(Eth2Frame), &ip, sizeof(ip));

    if (!data.empty()) {
        std::memcpy(frame.data() + sizeof(Eth2Frame) + sizeof(Ip4Header),
                    data.data(), data.size());
    }
    return frame;
}

/// Pull the IP payload out of an Ethernet frame. Sets protocol to 0xFF
/// (reserved) and payload to null when the frame is not usable IPv4.
/// Mirrors [D] AppleWin `IPRaw.cpp:134-162` @ d3c98bae.
void getIpPayload(const uint8_t* frame, int lengthOfFrame,
                  const uint8_t*& payload, size_t& lengthOfPayload,
                  uint32_t& source, uint8_t& protocol)
{
    protocol = 0xFF;
    payload  = nullptr;
    lengthOfPayload = 0;
    source = 0;

    const int minimumSize = static_cast<int>(sizeof(Eth2Frame) + sizeof(Ip4Header));
    if (lengthOfFrame <= minimumSize) return;

    Eth2Frame eth{};
    Ip4Header ip{};
    std::memcpy(&eth, frame, sizeof(eth));
    std::memcpy(&ip, frame + sizeof(Eth2Frame), sizeof(ip));

    if (eth.type != pom2::hostToNet16(0x0800)) return;
    if ((ip.ihlVersion >> 4) != 4) return;
    // MF or an offset: a fragment, never a whole datagram. [B] W5100 v1.2.8 p. 5
    // (page image) "Not support IP Fragmentation"; that the chip drops it is inferred.
    if ((pom2::netToHost16(ip.flagsFragment) & 0x3FFF) != 0) return;

    const uint16_t ipv4HeaderSize = static_cast<uint16_t>((ip.ihlVersion & 0x0F) * 4);
    const uint16_t ipPacketSize   = pom2::netToHost16(ip.len);
    const int      expectedSize   = static_cast<int>(sizeof(Eth2Frame)) + ipPacketSize;

    if (ipPacketSize <= ipv4HeaderSize) return;
    if (lengthOfFrame < expectedSize) return;
    if (ipv4HeaderSize < sizeof(Ip4Header)) return;

    protocol        = ip.proto;
    payload         = frame + sizeof(Eth2Frame) + ipv4HeaderSize;
    lengthOfPayload = static_cast<size_t>(ipPacketSize - ipv4HeaderSize);
    source          = ip.sourceAddress;
}


void putU16(std::vector<uint8_t>& out, uint16_t v)
{
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}
void putU32(std::vector<uint8_t>& out, uint32_t v)
{
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}
void putU64(std::vector<uint8_t>& out, uint64_t v)
{
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}
uint16_t getU16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t getU32(const uint8_t* p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
uint64_t getU64(const uint8_t* p)
{
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
    return v;
}

} // namespace

// ─────────────────────────────────────────────────────────────────────

W5100Device::W5100Device()
    : memory_(kW5100MemSize, 0)
{
    reset(true);
}

W5100Device::~W5100Device()
{
    for (size_t i = 0; i < kSocketCount; ++i) clearSocket(i);
}

// [D] AppleWin `Uthernet2.cpp:1362-1409` @ d3c98bae
void W5100Device::reset(bool powerCycle)
{
    modeRegister_ = 0;

    if (powerCycle) {
        // The indirect data address is deliberately NOT cleared by a soft
        // reset — [B] Uthernet II manual p. 10 (page image).
        dataAddress_ = 0;
        arpCache_.clear();
        if (resolver_) resolver_->clearCache();
        warnedCauses_ = 0;   // never on MR RST, the guest's own write: see the .h
    }

    for (size_t i = 0; i < kSocketCount; ++i) clearSocket(i);

    std::fill(memory_.begin(), memory_.end(), static_cast<uint8_t>(0));

    for (size_t i = 0; i < kSocketCount; ++i) {
        Socket& s = sockets_[i];
        const bool listenWarned = s.listenWarned && !powerCycle;
        s = Socket{};
        s.listenWarned = listenWarned;
        s.registerAddress = static_cast<uint16_t>(kW5100S0Base + (i << 8));
        resetRxTxBuffers(i);

        // [B] WIZnet W5100 v1.2.8, Sn_DHAR and Sn_TTL: $FF per octet and $80.
        for (uint8_t r = kW5100SnDhar0; r <= kW5100SnDhar5; ++r)
            setMem(static_cast<uint16_t>(s.registerAddress + r), 0xFF);
        setMem(static_cast<uint16_t>(s.registerAddress + kW5100SnTtl), 0x80);
    }

    // [B] WIZnet W5100 datasheet, RTR/RCR: 2000 units of 100 us, 8 retries.
    setMem(kW5100Rtr0, 0x07);
    setMem(kW5100Rtr1, 0xD0);
    setMem(kW5100Rcr,  0x08);
    // [B] W5100 v1.2.8 p. 24 (text layer). RMSR and TMSR both default to
    // 0x55 = 2 KB to each of the four sockets, for both directions.
    setRxSizes(0x55);
    setTxSizes(0x55);

    // [B] W5100 v1.2.8 p. 25. The DNS marker only overlays reads.
    setMem(kW5100Ptimer, 0x28);
}

void W5100Device::setVirtualDnsEnabled(bool enabled)
{
    virtualDns_ = enabled;
}

uint16_t W5100Device::readNetworkWord(uint16_t a) const
{
    // W5100 16-bit registers are big-endian (high byte first).
    return static_cast<uint16_t>((static_cast<uint16_t>(mem(a)) << 8) |
                                 mem(static_cast<uint16_t>(a + 1)));
}

uint32_t W5100Device::readAddress(uint16_t a) const
{
    // Kept in network byte order, as the socket interface takes it.
    uint32_t v;
    const uint8_t bytes[4] = { mem(a),
                               mem(static_cast<uint16_t>(a + 1)),
                               mem(static_cast<uint16_t>(a + 2)),
                               mem(static_cast<uint16_t>(a + 3)) };
    std::memcpy(&v, bytes, 4);
    return v;
}

// ── Socket lifecycle ──────────────────────────────────────────────────

// [B] W5100 datasheet v1.2.8 (WIZnet 2019) §§ 5.2.2-5.2.4 pp. 52, 58-59 — the RX
// header: UDP 8 (IP, port, size), IPRAW 6 (size excludes it), MACRAW 2 (size
// INCLUDES it; socket 0 only). [D] AppleWin `Uthernet2.cpp:212-234` @ d3c98bae.
void W5100Device::setSocketStatus(size_t i, uint8_t status)
{
    Socket& s = sockets_[i];
    s.status = status;
    switch (status) {
    case kW5100SnSrEstablished: s.headerSize = 0;         break;  // TCP: raw stream
    case kW5100SnSrUdp:         s.headerSize = 4 + 2 + 2; break;  // IP + port + len
    case kW5100SnSrIpRaw:       s.headerSize = 4 + 2;     break;  // IP + len
    case kW5100SnSrMacRaw:      s.headerSize = 2;         break;  // len
    default:                    s.headerSize = 0;         break;
    }
}

// Sn_IR is not decoration even when nothing polls the line: the stock WIZnet
// driver's `send()` polls it for SEND_OK and `connect()` waits on CON or
// TIMEOUT rather than on Sn_SR.
// [B] Uthernet II manual (2018-11-17) pp. 44-45 "Uthernet II Interrupts"
// (software arms IMR — $EF at $0016 — and CLIs) and p. 47 schematic (/INT →
// IC3 1G07 → slot IRQ; printed pp. 47-48, PDF 50-51, page image); [B]
// W5100 data sheet v1.2.8 § 4.1 IR p. 22: /INT stays low while any unmasked
// IR bit is set. Driven since 2026-12-22: interruptAsserted() →
// UthernetIICard::updateIrq (audit parite-uthernet2-2026-11-01, constat 4).
void W5100Device::raiseSocketIrq(size_t i, uint8_t bits)
{
    sockets_[i].interrupt = static_cast<uint8_t>(sockets_[i].interrupt | bits);
}

void W5100Device::setNameResolver(std::unique_ptr<W5100Resolver> resolver)
{
    resolver_ = std::move(resolver);
}

void W5100Device::setSocketFactory(
    std::unique_ptr<W5100SocketFactory> factory)
{
    socketFactory_ = std::move(factory);
}

void W5100Device::clearSocket(size_t i)
{
    Socket& s = sockets_[i];
    s.host.reset();   // the handle's destructor closes the host socket
    s.pendingTx.clear();
    s.closeAfterTx = false;
    // CLOSE clears Sn_IR here. [F] The data sheet (v1.2.8) is silent; [C]
    // ioLibrary socket.c:483 @ 86f8d55b clears it itself after CLOSE.
    // Settled by: Sn_IR read after CLOSE on a real Uthernet II.
    s.interrupt = 0;
    setSocketStatus(i, kW5100SnSrClosed);
}

// [D] AppleWin `Uthernet2.cpp:910-945` @ d3c98bae
void W5100Device::openSystemSocket(size_t i, W5100SocketKind kind,
                                   uint8_t status)
{
#if !POM2_HAS_SOCKETS
    (void)kind; (void)status;   // only the WASM leg compiles this branch
    clearSocket(i);
    if (firstWarning(kWarnNoSockets))   // per OPEN otherwise: see the .h
        log().warn("W5100", std::string("TCP/UDP sockets are unavailable in the WASM build") + kSaidOnce);
#else
    clearSocket(i);

    // The factory (W5100HostSockets.cpp) owns the hardening: SIGPIPE,
    // non-blocking mode, the Windows UDP reset ioctl. The device never builds
    // one (a layer violation): with none injected — `uthernet_slirp_restricted`
    // included — these modes stay CLOSED, as in the WASM build.
    if (!socketFactory_) return;
    auto host = socketFactory_->open(kind);
    if (!host) return;

    // Sn_PORT is the socket's LOCAL port, and the guest writes it BEFORE the
    // OPEN command ([B] W5100 data sheet v1.2.8 § 4.2 "Sn_PORT" p. 31: "the
    // set-up needs to be made before executing the OPEN Command").
    // Claiming it on the host socket is what the chip does: an NTP or TFTP
    // reply comes back to the port the guest named, and an unbound host
    // socket listened on an ephemeral one, so the guest timed out. Zero means "any", which is what
    // an unbound socket already is. (Not DHCP: port 68 is privileged and a
    // broadcast destination is fenced, so a W5100 DHCP client cannot run —
    // localPortAllowed / checkDestination, by design.)
    //
    // DATAGRAM SOCKETS ONLY. Nothing unsolicited can reach a TCP CLIENT — the
    // 4-tuple is fixed by the connect() — so binding Sn_PORT there buys the
    // guest nothing and costs it reconnects: WIZnet drivers pick one fixed
    // source port and re-OPEN with it, and the second connect fails EADDRINUSE
    // while the previous 4-tuple sits in TIME_WAIT. The chip has no such
    // problem (it owns the port and its own TCP state machine); the host stack
    // does. IPRAW/MACRAW never reach here at all — they go through the
    // NetworkBackend, not through a socket.
    if (kind == W5100SocketKind::Udp) {
        const uint16_t localPort = readNetworkWord(
            static_cast<uint16_t>(sockets_[i].registerAddress + kW5100SnPort0));
        // See localPortAllowed(): the guest picks a port on the HOST here, so
        // a refused one falls back to the ephemeral port the kernel assigns —
        // outbound request/response still works, which is every exchange an
        // Apple II program is likely to attempt.
        if (localPort != 0 && localPortAllowed(localPort, ownListenerPorts_)) {
            host->bind(localPort);   // logged, not fatal
        } else if (localPort != 0 && firstWarning(kWarnLocalPort)) {
            log().warn("W5100", "socket " + std::to_string(i) +
                                ": refusing to claim local port " +
                                std::to_string(localPort) +
                                " — using an ephemeral port instead" + kSaidOnce);
        }
    }

    sockets_[i].host = std::move(host);
    setSocketStatus(i, status);
#endif
}

// [D] AppleWin `Uthernet2.cpp:947-1001` @ d3c98bae
void W5100Device::openSocket(size_t i)
{
    Socket& s = sockets_[i];
    clearSocket(i);

    const uint8_t mr = mem(static_cast<uint16_t>(s.registerAddress + kW5100SnMr));
    const uint8_t protocol = static_cast<uint8_t>(mr & kW5100SnMrProtoMask);
    const bool wantsDns = (protocol & kW5100SnVirtualDns) != 0;

    // A DNS-mode open on a build/config with virtual DNS off is a no-op:
    // the socket stays CLOSED rather than silently connecting somewhere.
    if (wantsDns && !virtualDns_) {
        if (firstWarning(kWarnDnsDisabled))
            log().warn("W5100", std::string("socket opened in virtual-DNS mode but virtual DNS is disabled") + kSaidOnce);
        return;
    }

    switch (protocol) {
    case kW5100SnMrIpRaw:
    case kW5100SnMrIpRaw | kW5100SnVirtualDns:
        setSocketStatus(i, kW5100SnSrIpRaw);
        break;
    case kW5100SnMrMacRaw:
        // Socket 0 only ([B] W5100 data sheet v1.2.8 Sn_MR p. 27, "In case of
        // socket 0, MACRAW and PPPoE mode exist", and § 5.2.4 p. 58, "only
        // supported in socket 0", page image); elsewhere OPEN leaves it CLOSED. Accepting
        // it gave sockets 1-3 a transmit path the receive side never fed.
        if (i == 0) setSocketStatus(i, kW5100SnSrMacRaw);
        break;
    case kW5100SnMrTcp:
    case kW5100SnMrTcp | kW5100SnVirtualDns:
        openSystemSocket(i, W5100SocketKind::Tcp, kW5100SnSrInit);
        break;
    case kW5100SnMrUdp:
    case kW5100SnMrUdp | kW5100SnVirtualDns:
        openSystemSocket(i, W5100SocketKind::Udp, kW5100SnSrUdp);
        break;
    default:
        break;
    }

    if (wantsDns) resolveDns(i);

    resetRxTxBuffers(i);
}

void W5100Device::closeSocket(size_t i)
{
    clearSocket(i);
}

// [D] AppleWin `Uthernet2.cpp:1039-1075` @ d3c98bae
void W5100Device::connectSocket(size_t i)
{
#if !POM2_HAS_SOCKETS
    (void)i;
#else
    Socket& s = sockets_[i];
    if (!s.host) return;
    // CONNECT is only taken from SOCK_INIT (TCP, freshly opened): [B] W5100 data sheet v1.2.8
    // p. 30 (page image), there "the command type (LISTEN or CONNECT) of Sn_CR will decide
    // the operation type"; [F] what the chip does with it elsewhere. Accepting it on a UDP socket used to connect() the datagram fd, flip the status to
    // ESTABLISHED and
    // drop the 8-byte UDP RX header the driver still expects.
    if (s.status != kW5100SnSrInit) return;

    // Already in network byte order in the registers, and the interface
    // takes them that way — no sockaddr here, which is the point: this is a
    // device, and sockaddr belongs to the host socket layer.
    const uint32_t destinationAddress =
        readAddress(static_cast<uint16_t>(s.registerAddress + kW5100SnDipr0));
    // Destination policy — see checkDestination(). DIPR 0.0.0.0 is also this
    // card's "DNS resolution failed" marker, and it is caught by the 0/8 rule.
    const DestinationVerdict verdict =
        checkDestination(destinationAddress, allowLoopback_);
    if (!verdict.allowed) {
        if (firstWarning(static_cast<WarnCause>(kWarnConnectRefused + verdict.kind)))
            log().warn("W5100", "socket " + std::to_string(i) + ": CONNECT to " +
                       dottedQuad(destinationAddress) + " refused — " + verdict.reason + kSaidOnce);
        clearSocket(i);
        // The real chip's CONNECT to an unreachable destination ends in
        // SOCK_CLOSED + TIMEOUT ([B] data sheet v1.2.8 § 4.2 pp. 27, 29-30), which is the
        // failure a driver waiting on Sn_IR is written to see.
        raiseSocketIrq(i, kW5100SnIrTimeout);
        return;
    }
    uint16_t port;
    const uint8_t portBytes[2] = {
        mem(static_cast<uint16_t>(s.registerAddress + kW5100SnDport0)),
        mem(static_cast<uint16_t>(s.registerAddress + kW5100SnDport1))
    };
    std::memcpy(&port, portBytes, 2);

    switch (s.host->connect(destinationAddress, port)) {
        case W5100ConnectResult::Connected:
            setSocketStatus(i, kW5100SnSrEstablished);
            raiseSocketIrq(i, kW5100SnIrCon);       // [B] data sheet v1.2.8 § 4.2 p. 29
            return;
        case W5100ConnectResult::InProgress:
            setSocketStatus(i, kW5100SnSrSynSent);
            return;
        case W5100ConnectResult::Failed:
            // The reason is logged by the socket layer, which still has errno.
            if (firstWarning(kWarnHostConnect)) log().warn("W5100", "connect() refused by the host");
            clearSocket(i);
            raiseSocketIrq(i, kW5100SnIrTimeout);
            return;
    }
#endif
}

// A local listener is opt-in. Unsupported transports, denied ports and bind
// failures answer CLOSED + TIMEOUT rather than stranding a guest in INIT.
// Warn once per socket/reset so a guest retry loop cannot flood the log.
void W5100Device::listenSocket(size_t i)
{
    Socket& s = sockets_[i];
    // [B] W5100 data sheet v1.2.8 p. 30 (page image): SOCK_LISTEN "is shown in case
    // that LISTEN commands are given to Sn_CR at the SOCK_INIT status". From
    // any other status the command is not a LISTEN at all, and it used to
    // fall into the refusal below — tearing down a live ESTABLISHED socket
    // and raising TIMEOUT on it (NET-4, bug hunt 2026-11-01 round 2). [F]
    // What the silicon does then is not documented; ignoring it is the
    // reading that destroys nothing. Settled by: LISTEN on an ESTABLISHED
    // socket of a real Uthernet II.
    if (s.status != kW5100SnSrInit) return;
    const uint16_t port = readNetworkWord(s.registerAddress + kW5100SnPort0);
    // [B] W5100 data sheet v1.2.8 § 4.2 LISTEN p. 27, CON p. 29, Sn_SR p. 30:
    // INIT -> LISTEN -> ESTABLISHED + CON. Bind locally only, under the existing
    // loopback opt-in; preserve the local-port fence used by UDP.
    // Another of OUR sockets already listening on this port: the host bind
    // would fail anyway, and the host side's "is the port taken" probe would
    // otherwise connect to that listener — a phantom client for the guest.
    bool ownListener = false;
    for (size_t k = 0; k < sockets_.size(); ++k)
        if (k != i && sockets_[k].status == kW5100SnSrListen &&
            readNetworkWord(sockets_[k].registerAddress + kW5100SnPort0) == port)
            ownListener = true;
    if (s.status == kW5100SnSrInit && s.host && allowLoopback_ && !ownListener &&
        localPortAllowed(port, ownListenerPorts_) && s.host->listen(port)) {
        setSocketStatus(i, kW5100SnSrListen);
        return;
    }
    const bool warned = sockets_[i].listenWarned;
    clearSocket(i);
    sockets_[i].listenWarned = true;
    if (!warned) {
        log().warn("W5100", "socket " + std::to_string(i) +
                            ": LISTEN is not supported for this socket/port "
                            "(requires loopback enabled and a free allowed port) — "
                            "answering SOCK_CLOSED + TIMEOUT (said once per "
                            "socket until the card is reset)");
    }
    raiseSocketIrq(i, kW5100SnIrTimeout);
}

// [D] AppleWin `Uthernet2.cpp:1077-1102` @ d3c98bae
void W5100Device::runSocketCommand(size_t i, uint8_t value)
{
    switch (value) {
    case kW5100SnCrOpen:    openSocket(i);   break;
    case kW5100SnCrListen:  listenSocket(i); break;
    case kW5100SnCrConnect: connectSocket(i); break;
    case kW5100SnCrClose:   closeSocket(i);  break;
    case kW5100SnCrDiscon:
        // [B] W5100 data sheet v1.2.8 § 4.2 Sn_CR p. 27 (page image): DISCON "only used in TCP
        // mode"; [D] AppleWin Uthernet2.cpp:1077-1102 @ d3c98bae closes in every state. [F] UDP/IPRAW/
        // MACRAW. Settled by: DISCON on a card's SOCK_UDP socket, then Sn_SR. With no connection it is ignored, only CLOSE frees the socket:
        // [C] Spectranet ROM, on a real W5100 (fixes 6a4f06b9 SOCK_INIT, 320a1e5d SOCK_LISTEN);
        // [C] ioLibrary socket.c:606 @ 86f8d55b; [A] W5500, forum.wiznet.io/t/1356 (INIT).
        // [B] W5100S v1.2.0 p. 42 (page image): DISCON acts in ESTABLISHED or CLOSE_WAIT.
        if (const auto s = sockets_[i].status; s == kW5100SnSrInit || s == kW5100SnSrListen) break;
        if (sockets_[i].closeAfterTx) break;   // said twice: the first still drains ([F] the chip's answer)
        // Graceful: the FIN follows the data the guest was already told was
        // sent (SEND_OK). CLOSE does not wait: [B] v1.2.8 p. 28 (text), no
        // termination process; [B] W5100S v1.2.0 p. 42: no FIN goes out. Known
        // difference: the host's close does tell the peer.
        // From CLOSE_WAIT too (bug hunt 2026-11-01 round 2, NET-1): the peer
        // half-closed, the guest may still SEND (`sendData` allows it), and
        // a short write parks a tail here after SEND_OK. The HTTP/1.0 and
        // IRC shape — and DISCON used to drop that tail with the fd.
        // [B] data sheet v1.2.8 § 4.2 Sn_SR p. 30 (page image): CLOSE_WAIT "can be closed
        // by receiving the DISCON or CLOSE commands"; FIN_WAIT and LAST_ACK
        // are listed among the statuses "shown in the process of connection
        // termination". [B] RFC 793 § 3.2 (state diagram): CLOSE from
        // ESTABLISHED goes to FIN-WAIT, from CLOSE-WAIT to LAST-ACK.
        if ((sockets_[i].status == kW5100SnSrEstablished ||
             sockets_[i].status == kW5100SnSrCloseWait) &&
            !sockets_[i].pendingTx.empty()) {
            const bool passive = sockets_[i].status == kW5100SnSrCloseWait;
            sockets_[i].closeAfterTx = true;
            setSocketStatus(i, passive ? kW5100SnSrLastAck : kW5100SnSrFinWait);
        } else {
            if (sockets_[i].host) sockets_[i].host->finish();   // a FIN: [B] v1.2.8 p. 27, "sends a connection termination request"
            const bool open = sockets_[i].status != kW5100SnSrClosed;   // [B] v1.2.8 p. 30 (page image): CLOSED, "no operation occurs"
            closeSocket(i);
            // [B] W5100 datasheet § 4.2, Sn_IR bit 1: DISCON "is set as '1'
            // if connection termination is requested or finished" — the
            // guest's own DISCON counts, not only a FIN from the peer. The
            // datasheet's "First method" (§ 5.2.1.1) has the driver wait on
            // that bit to reach the CLOSED stage, and POM2 cleared Sn_IR on
            // the way through `clearSocket`, so such a driver looped
            // forever. Raised after the close so it survives the clear.
            // `docs/audits/parite-uthernet2-2026-11-01.md`, constat 3.
            if (open) raiseSocketIrq(i, kW5100SnIrDiscon);
        }
        break;
    case kW5100SnCrSend:
    // SEND_MAC is SEND with the ARP step skipped ([B] data sheet v1.2.8 § 4.2
    // "Sn_CR" p. 28). POM2 runs
    // UDP over a host socket, which does its own address resolution, so the
    // two commands are the same transmission here — and falling through to
    // `default: break` meant a driver that uses SEND_MAC (the WIZnet UDP
    // example does, once it has cached the peer's MAC) lost EVERY datagram
    // while the TX ring filled up behind it.
    case kW5100SnCrSendMac: sendData(i);     break;
    case kW5100SnCrSendKeep:
        // The host stack owns keep-alives: nothing to transmit. [E] SEND_OK
        // is POM2's answer. Against it: [B] v1.2.8 p. 28 (text) names only TIMEOUT,
        // [B] W5100S v1.2.0 p. 43 keeps SENDOK for SEND, [C] ioLibrary
        // socket.c:1517-1525 @ 86f8d55b never polls it here.
        if (sockets_[i].status == kW5100SnSrEstablished ||
            sockets_[i].status == kW5100SnSrCloseWait)
            raiseSocketIrq(i, kW5100SnIrSendOk);
        break;
    case kW5100SnCrRecv:
        updateRsr(i);
        // [B] data sheet v1.2.8 § 4.2 pp. 28-29 (text), Sn_IR bit 2: RECV "is set as '1'
        // whenever W5100 receives data. And it is also set as '1' if received
        // data remains after execute CMD_RECV command." POM2 raised it on
        // arrival only, so a driver written to the datasheet's own "First
        // method" (§ 5.2.1.1: `If (Sn_IR(RECV bit) == '1') goto Receiving
        // Process`) stalled on data already sitting in the ring whenever it
        // consumed less than it had been given.
        // `docs/audits/parite-uthernet2-2026-11-01.md`, constat 2.
        if (sockets_[i].rxSize > 0)   // updateRsr() just recomputed it
            raiseSocketIrq(i, kW5100SnIrRecv);
        break;
    default: break;
    }
}

// ── Buffer geometry ───────────────────────────────────────────────────

// [B] W5100 datasheet v1.2.8 RMSR/TMSR p. 24 — 2 bits a socket, 1/2/4/8 KB from
// socket 0 within 8 KB; one that does not fit "should not be used" (0xAA:
// sockets 2-3 get 0, as here). [D] AppleWin `Uthernet2.cpp:441-485` @ d3c98bae.
// [F] A socket that PARTLY fits gets the largest power of two left: POM2's
// choice. Settled by: RMSR = $0C on a real card, where socket 1's ring wraps.
namespace {
// Ring sizes stay powers of two (the pointer arithmetic masks with size - 1):
// a clamped allocation (1 KB + 8 KB leaves 7 KB) is rounded down.
inline uint16_t floorPow2(uint16_t v)
{
    while (v & (v - 1)) v = static_cast<uint16_t>(v & (v - 1));
    return v;
}
} // namespace

void W5100Device::setTxSizes(uint8_t value)
{
    setMem(kW5100Tmsr, value);
    uint16_t base = kW5100TxBase;
    const uint16_t end = kW5100RxBase;
    for (Socket& s : sockets_) {
        s.transmitBase = base;
        const uint8_t bits = static_cast<uint8_t>(value & 0x03);
        value = static_cast<uint8_t>(value >> 2);
        uint16_t size = static_cast<uint16_t>(1u << (10 + bits));
        if (static_cast<uint32_t>(base) + size > end)
            size = floorPow2(static_cast<uint16_t>(end - base));
        s.transmitSize = size;
        base = static_cast<uint16_t>(base + size);
    }
}

void W5100Device::setRxSizes(uint8_t value)
{
    setMem(kW5100Rmsr, value);
    uint16_t base = kW5100RxBase;
    const uint32_t end = kW5100MemSize;
    size_t i = 0;
    for (Socket& s : sockets_) {
        s.receiveBase = base;
        const uint8_t bits = static_cast<uint8_t>(value & 0x03);
        value = static_cast<uint8_t>(value >> 2);
        uint16_t size = static_cast<uint16_t>(1u << (10 + bits));
        if (static_cast<uint32_t>(base) + size > end)
            size = floorPow2(static_cast<uint16_t>(end - base));
        s.receiveSize = size;
        base = static_cast<uint16_t>(base + size);
        // The chip state may predate this geometry (guest rewrote RMSR
        // with data staged, or a snapshot is being restored).
        clampRingState(i++);
    }
}

void W5100Device::clampRingState(size_t i)
{
    Socket& s = sockets_[i];
    if (s.receiveSize == 0) {
        s.rxWrite = 0;
        s.rxSize  = 0;
        return;
    }
    // rxWrite is a free-running 16-bit counter. Mask only at memory access.
    if (s.rxSize > s.receiveSize) s.rxSize = s.receiveSize;
}

// [D] AppleWin `Uthernet2.cpp:487-502` @ d3c98bae
uint16_t W5100Device::txDataSize(size_t i) const
{
    const Socket& s = sockets_[i];
    const uint16_t size = s.transmitSize;
    if (size == 0) return 0;

    // See stagedTxBytes(): the unmasked difference is the datasheet's, the
    // masked modulo is what a driver that reduces Sn_TX_WR to the ring leaves
    // behind, and both have to work.
    const uint16_t rd = readNetworkWord(
        static_cast<uint16_t>(s.registerAddress + kW5100SnTxRd0));
    const uint16_t wr = readNetworkWord(
        static_cast<uint16_t>(s.registerAddress + kW5100SnTxWr0));

    return stagedTxBytes(rd, wr, size);
}

uint8_t W5100Device::txFreeSizeRegister(size_t i, unsigned shift) const
{
    const Socket& s = sockets_[i];
    const uint16_t size    = s.transmitSize;
    const uint16_t present = txDataSize(i);
    uint16_t free = static_cast<uint16_t>(size - present);

    // Sn_TX_FSR ([B] v1.2.8 § 4.2 p. 33) is the ONLY backpressure signal the guest has, and
    // the ring pointers alone do not tell the whole story: sendData advances
    // Sn_TX_RD to Sn_TX_WR BEFORE knowing whether the host socket accepted the
    // bytes, parking the remainder in pendingTx. So the ring read "empty" on
    // every poll while a host-side backlog piled up — a guest that polls FSR
    // exactly as the datasheet says, before every chunk, was told to keep
    // going, and lost up to a megabyte before flushPendingTx gave up and closed
    // the connection on it. Counting the backlog is what turns "the peer is
    // slower than the emulated CPU" from silent data loss into ordinary flow
    // control; poll() drains pendingTx, so the value recovers on its own.
    const std::size_t backlog = s.pendingTx.size();
    free = (backlog >= free) ? 0 : static_cast<uint16_t>(free - backlog);
    return indexByte(free, shift);
}

uint8_t W5100Device::rxDataSizeRegister(size_t i, unsigned shift) const
{
    return indexByte(sockets_[i].rxSize, shift);
}

// [D] AppleWin `Uthernet2.cpp:897-908` @ d3c98bae starts at zero as here.
// [B] W5100 v1.2.8 p. 36 (page image): $0000 in the Sn_RX_RD heading, "random" in
// the text. [C] ii-sound player.s:265 @ 757e3126 needs 0 after an MR reset and
// OPEN. [F] After a second OPEN with no reset: read it on a real card.
void W5100Device::resetRxTxBuffers(size_t i)
{
    Socket& s = sockets_[i];
    s.rxWrite = 0;
    s.rxSize  = 0;
    for (uint8_t r : { kW5100SnTxRd0, kW5100SnTxRd1, kW5100SnTxWr0,
                       kW5100SnTxWr1, kW5100SnRxRd0, kW5100SnRxRd1 })
        setMem(static_cast<uint16_t>(s.registerAddress + r), 0x00);
}

// [B] W5100 v1.2.8 p. 36, [C] WIZnet w5100.h @ 86f8d55b, lines 543–573.
// RECV commits Sn_RX_RD. Equal physical offsets can be a whole turn
// apart. Older snapshots store a masked write offset and never fill
// the ring, so keep accepting masked differences for partial reads.
void W5100Device::updateRsr(size_t i)
{
    Socket& s = sockets_[i];
    const uint16_t size = s.receiveSize;
    if (size == 0) { s.rxSize = 0; return; }
    const uint16_t mask = static_cast<uint16_t>(size - 1);

    const uint16_t rd = readNetworkWord(
        static_cast<uint16_t>(s.registerAddress + kW5100SnRxRd0));
    const uint16_t unread = static_cast<uint16_t>(s.rxWrite - rd);
    if (s.rxSize == size && unread == size) return;
    s.rxSize = static_cast<uint16_t>(unread & mask);
}

// ── RX ring writers ([D] AppleWin `Uthernet2.cpp:119-180` @ d3c98bae) ───────────

void W5100Device::ringWrite8(size_t i, uint8_t v)
{
    Socket& s = sockets_[i];
    if (s.receiveSize == 0) return;
    setMem(static_cast<uint16_t>(s.receiveBase + (s.rxWrite % s.receiveSize)), v);
    ++s.rxWrite;
    ++s.rxSize;
}

void W5100Device::ringWrite16(size_t i, uint16_t v)
{
    // W5100 in-band lengths are big-endian, like its registers.
    ringWrite8(i, indexByte(v, 8));
    ringWrite8(i, indexByte(v, 0));
}

void W5100Device::ringWriteData(size_t i, const uint8_t* data, size_t len)
{
    for (size_t c = 0; c < len; ++c) ringWrite8(i, data[c]);
}

bool W5100Device::ringHasRoomFor(size_t i, size_t len) const
{
    const Socket& s = sockets_[i];
    return s.rxSize + s.headerSize <= s.receiveSize && len <= ringFreeRoom(i);
}

uint16_t W5100Device::ringFreeRoom(size_t i) const
{
    const Socket& s = sockets_[i];
    // Signed on purpose: clampRingState keeps rxSize <= receiveSize, but
    // an unsigned underflow here once meant "~64 K free" in a 1 KB ring.
    const int total = static_cast<int>(s.receiveSize) - static_cast<int>(s.rxSize);
    return total > s.headerSize ? static_cast<uint16_t>(total - s.headerSize) : 0;
}

// ── Receive ───────────────────────────────────────────────────────────

// [D] AppleWin `Uthernet2.cpp:747-770` @ d3c98bae
void W5100Device::receiveOnePacket(size_t i)
{   // A Step Back replay receives nothing off the host (HostIoEpoch.h, W5100Device.h).
    switch (pom2::HostReplayMute::active() ? kW5100SnSrClosed : sockets_[i].status) {
    case kW5100SnSrMacRaw:
    case kW5100SnSrIpRaw:
        receiveOnePacketRaw();
        break;
    case kW5100SnSrEstablished:
    case kW5100SnSrUdp:
        receiveOnePacketFromSocket(i);
        break;
    default:
        break;
    }
}

// [D] AppleWin `Uthernet2.cpp:704-745` @ d3c98bae
void W5100Device::receiveOnePacketFromSocket(size_t i)
{
#if !POM2_HAS_SOCKETS
    (void)i;
#else
    Socket& s = sockets_[i];
    if (!s.isOpen()) return;

    // Only ESTABLISHED and UDP reach here (receiveOnePacket dispatches the
    // raw modes elsewhere and nothing else at all), and the two protocols
    // want opposite treatment on every branch below, so decide once.
    const bool isUdp = (s.status == kW5100SnSrUdp);

    const uint16_t freeRoom = ringFreeRoom(i);
    // TCP can fill the last byte. A zero-length UDP datagram still
    // needs its eight-byte header. Read a complete datagram, dropping
    // it if it cannot fit, as on the wire (see TODO § [Network]).
    if (isUdp ? !ringHasRoomFor(i, 0) : freeRoom == 0) return;

    uint8_t buffer[kMaxDatagram];
    // A DATAGRAM read must be sized against a whole datagram, NOT against
    // the ring's free room. recvfrom keeps no remainder: whatever does not
    // fit the supplied buffer is discarded, and the two families disagree
    // about how loudly. POSIX returns the truncated count with errno
    // untouched, so a short buffer stamps a wrong in-band length into the
    // ring and hands the guest a silently corrupt datagram; Winsock fails
    // the call with WSAEMSGSIZE, which the error arm below used to read as
    // "socket is dead". Reading whole datagrams removes both. A TCP read
    // is a stream and stays clamped to the ring, since bytes taken out of
    // the socket and then dropped would tear a hole in it.
    const size_t want = isUdp
        ? sizeof(buffer)
        : std::min<size_t>(freeRoom, sizeof(buffer));

    // The source address and port come back in the result. No sockaddr at
    // this layer: that belongs to the host socket implementation.
    const auto rx = s.host->receive(buffer, want);
    // Keep the signed-`got` shape the branches below are written against: they
    // distinguish a zero-length datagram from an orderly EOF from an error,
    // and that three-way split is the delicate part. The seam only changes
    // where the bytes come from.
    const long got = (rx.status == W5100IoStatus::Ok)
                         ? static_cast<long>(rx.bytes)
                         : -1L;
    if (got >= 0 && isUdp) {
        // got == 0 is a legitimate ZERO-LENGTH datagram — the empty
        // keepalive/probe several period stacks send — and never a peer
        // close, which is a concept datagram sockets do not have. The
        // real chip stages the 8-byte header with a length of 0 for it.
        // Treating it as a close destroyed the guest's socket.
        const size_t length = static_cast<size_t>(got);
        // Whole datagram or none: a message-oriented socket has no way to
        // hand the guest half of one, and the in-band length that follows
        // must describe what actually lands in the ring. The datagram is
        // dropped, which is exactly what a real network does when a
        // receiver cannot take it.
        if (!ringHasRoomFor(i, length)) return;

        // UDP prepends source IP + source port + length. [B] v1.2.8 p. 53 (page
        // image): the length is the payload's alone. The Uthernet II manual p. 35
        // counts the 8 header bytes in; the chip maker's text is followed.
        const uint8_t* ip = reinterpret_cast<const uint8_t*>(&rx.sourceAddress);
        ringWriteData(i, ip, 4);
        const uint8_t* port = reinterpret_cast<const uint8_t*>(&rx.sourcePort);
        ringWriteData(i, port, 2);
        ringWrite16(i, static_cast<uint16_t>(length));
        ringWriteData(i, buffer, length);
        bytesReceived_ += static_cast<uint64_t>(length);
        raiseSocketIrq(i, kW5100SnIrRecv);   // [B] data sheet v1.2.8 § 4.2 p. 29
    } else if (got > 0) {
        // TCP is a raw stream with no header at all, and `want` above
        // already fitted it to the ring.
        ringWriteData(i, buffer, static_cast<size_t>(got));
        bytesReceived_ += static_cast<uint64_t>(got);
        raiseSocketIrq(i, kW5100SnIrRecv);
    } else if (got == 0) {
        // Orderly shutdown by the peer — half-close, not a dead socket.
        // The chip parks in SOCK_CLOSE_WAIT ([B] data sheet v1.2.8 p. 30, page image): the guest may
        // still SEND its remaining data (the fd stays open for writing) and
        // ends the session with DISCON/CLOSE. Jumping straight to CLOSED
        // broke every driver that drains-then-disconnects on SR=$1C.
        setSocketStatus(i, kW5100SnSrCloseWait);
        raiseSocketIrq(i, kW5100SnIrDiscon);   // FIN: [B] v1.2.8 § 5.2.1.1 p. 46
    } else {
        if (rx.status == W5100IoStatus::WouldBlock) return;   // nothing yet
        // On a datagram socket a failure can describe the packet rather
        // than the socket — Winsock reports an oversized datagram
        // (WSAEMSGSIZE) and somebody else's ICMP port-unreachable
        // (WSAECONNRESET, raised on the NEXT recvfrom of an unconnected
        // UDP socket) through the same channel as a genuine fault. Those
        // must cost one datagram, not the guest's socket. On TCP the very
        // same ECONNRESET IS the connection dying, so the tolerance is
        // strictly UDP-only. SocketCompat.h, trap 7.
        if (rx.status == W5100IoStatus::Discarded) return;
        const bool tcp = sockets_[i].status == kW5100SnSrEstablished || sockets_[i].status == kW5100SnSrCloseWait
                      || sockets_[i].status == kW5100SnSrFinWait || sockets_[i].status == kW5100SnSrLastAck;
        clearSocket(i);
        // [B] W5100S v1.2.0 p. 43 (page image): DISCON is set when an "RST Packet
        // received"; that the W5100 does the same is inferred from its successor.
        if (tcp) raiseSocketIrq(i, kW5100SnIrDiscon);
    }
#endif
}

// [D] AppleWin `Uthernet2.cpp:595-659` @ d3c98bae — one shared raw-frame path: whichever socket
// is in IPRAW gets first refusal (filtered by IP protocol number), and
// socket 0 in MACRAW is the fallback that takes everything else.
void W5100Device::receiveOnePacketRaw()
{
    if (!backend_) return;

    bool acceptAll = false;
    int  macRawSocket = -1;

    // MACRAW is socket 0 only on the W5100.
    if (sockets_[0].status == kW5100SnSrMacRaw) {
        macRawSocket = 0;
        const uint8_t mr = mem(static_cast<uint16_t>(
            sockets_[0].registerAddress + kW5100SnMr));
        // MF clear = do not filter, hand up every frame on the wire.
        acceptAll = (mr & kW5100SnMrMf) == 0;
    }

    uint8_t buffer[kMaxEthFrame];
    const std::array<uint8_t, 6> ourMac = macAddress();

    // Loop until a frame passes the MAC filter, or the backend runs dry.
    int len;
    bool isForUs = false;
    bool isBroadcast = false;
    while ((len = backend_->receive(buffer, sizeof(buffer))) > 0) {
        if (len < kEthMinimumSize) continue;

        isForUs      = std::memcmp(buffer, ourMac.data(), 6) == 0;
        static const uint8_t kBroadcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
        isBroadcast  = std::memcmp(buffer, kBroadcast, 6) == 0;
        if (isForUs || isBroadcast || acceptAll) break;
    }
    if (len <= 0) return;
    pom2::noteHostExchange();   // a frame taken for the guest: no replay across it (W5100Device.h)
    // ARP for SIPR, answered in hardware by the real chip: libslirp learns the
    // guest's MAC from it alone. Not while socket 0 is in MACRAW: that guest
    // runs its own stack (IP65) and answers its own ARP.
    if (macRawSocket < 0 && answerArp(buffer, len)) return;

    const uint8_t* payload = nullptr;
    size_t   lengthOfPayload = 0;
    uint32_t source = 0;
    uint8_t  packetProtocol = 0xFF;
    getIpPayload(buffer, len, payload, lengthOfPayload, source, packetProtocol);

    // IPRAW always filters by MAC, so a frame addressed to somebody else
    // (only here because MACRAW asked for everything) can never take it.
    int ipRawSocket = -1;
    if (isForUs || isBroadcast) {
        for (size_t i = 0; i < kSocketCount; ++i) {
            if (sockets_[i].status != kW5100SnSrIpRaw) continue;
            const uint8_t socketProtocol = mem(static_cast<uint16_t>(
                sockets_[i].registerAddress + kW5100SnProto));
            if (payload && packetProtocol == socketProtocol) {
                ipRawSocket = static_cast<int>(i);
                break;
            }
        }
    }

    if (ipRawSocket >= 0) {
        receiveOnePacketIpRaw(static_cast<size_t>(ipRawSocket), payload,
                              lengthOfPayload, source);
    } else if (macRawSocket >= 0) {
        receiveOnePacketMacRaw(static_cast<size_t>(macRawSocket), buffer, len);
    }
    // Otherwise the frame is dropped, exactly as the chip would.
}

bool W5100Device::answerArp(const uint8_t* frame, int len)
{
    // Ethernet II + ARP for IPv4 over Ethernet: 14 + 28 bytes.
    if (len < 42 || frame[12] != 0x08 || frame[13] != 0x06) return false;
    const uint8_t* arp = frame + 14;
    if (arp[0] != 0x00 || arp[1] != 0x01 || arp[2] != 0x08 || arp[3] != 0x00 ||
        arp[4] != 6 || arp[5] != 4) return true;             // ARP, not ours
    if (arp[6] != 0x00 || arp[7] != 0x01) return true;       // not a request
    uint8_t sipr[4];
    for (int k = 0; k < 4; ++k)
        sipr[k] = mem(static_cast<uint16_t>(kW5100Sipr0 + k));
    if ((sipr[0] | sipr[1] | sipr[2] | sipr[3]) == 0 ||
        std::memcmp(arp + 24, sipr, 4) != 0) return true;    // not for SIPR

    const std::array<uint8_t, 6> ourMac = macAddress();
    uint8_t reply[60]{};                                     // min Ethernet frame
    std::memcpy(reply, arp + 8, 6);                          // to the asker
    std::memcpy(reply + 6, ourMac.data(), 6);
    reply[12] = 0x08; reply[13] = 0x06;
    uint8_t* r = reply + 14;
    r[0] = 0x00; r[1] = 0x01; r[2] = 0x08; r[3] = 0x00; r[4] = 6; r[5] = 4;
    r[6] = 0x00; r[7] = 0x02;                                // reply
    std::memcpy(r + 8, ourMac.data(), 6);                    // sender = us
    std::memcpy(r + 14, sipr, 4);
    std::memcpy(r + 18, arp + 8, 6);                         // target = asker
    std::memcpy(r + 24, arp + 14, 4);
    backend_->transmit(reply, static_cast<int>(sizeof reply));
    return true;
}

// [B] W5100 v1.2.8 § 5.2.4 p. 59; [D] AppleWin `Uthernet2.cpp:661-680` @ d3c98bae
void W5100Device::receiveOnePacketMacRaw(size_t i, const uint8_t* data, int size)
{
    if (!ringHasRoomFor(i, static_cast<size_t>(size))) return;   // drop
    // MACRAW's in-band length INCLUDES the two length bytes themselves.
    ringWrite16(i, static_cast<uint16_t>(size + 2));
    ringWriteData(i, data, static_cast<size_t>(size));
    bytesReceived_ += static_cast<uint64_t>(size);
    // RECV is not a TCP/UDP flag — [B] data sheet v1.2.8 § 4.2 p. 29 raises it whenever data
    // lands in the RX ring, whatever the socket's mode. Only the socket paths
    // set it, so the common IR (derived from Sn_IR) stayed 0 and a raw-mode
    // guest that gates on the bit dropped every frame it had just staged.
    raiseSocketIrq(i, kW5100SnIrRecv);
}

// [B] W5100 v1.2.8 § 5.2.3 p. 58; [D] AppleWin `Uthernet2.cpp:682-701` @ d3c98bae
void W5100Device::receiveOnePacketIpRaw(size_t i, const uint8_t* payload,
                                        size_t len, uint32_t source)
{
    if (!payload || !ringHasRoomFor(i, len)) return;   // drop
    // IPRAW header: source IP (network order, as-is) then payload length,
    // which does NOT include the header.
    const uint8_t* ip = reinterpret_cast<const uint8_t*>(&source);
    ringWriteData(i, ip, 4);
    ringWrite16(i, static_cast<uint16_t>(len));
    ringWriteData(i, payload, len);
    bytesReceived_ += static_cast<uint64_t>(len);
    raiseSocketIrq(i, kW5100SnIrRecv);   // § 4.2, as above
}

// ── Transmit ──────────────────────────────────────────────────────────

// [D] AppleWin `Uthernet2.cpp:844-895` @ d3c98bae — SEND drains the TX ring between the read and
// write pointers, moves the read pointer to meet the write pointer, then
// dispatches by socket protocol.
void W5100Device::sendData(size_t i)
{
    Socket& s = sockets_[i];
    const uint16_t size = s.transmitSize;
    if (size == 0) return;

    // NOTHING IS CONSUMED UNLESS SOMETHING WILL TRANSMIT IT. A SEND issued in
    // a state that cannot dispatch — SOCK_INIT, or SYN_SENT while a
    // non-blocking connect is still in flight — used to fall through to the
    // `default:` arm below with Sn_TX_RD already advanced, so the ring was
    // emptied and the bytes went nowhere. That is the first request of every
    // driver that fires CONNECT and SEND back to back, deleted. [B] data
    // sheet v1.2.8 § 4.2 Sn_CR p. 27: cleared "after performing the commands".
    // [F] that a SEND in SOCK_INIT/SYN_SENT is ignored rather than queued:
    // POM2's reading. Settled by: SEND right after CONNECT on a real card,
    // reading Sn_TX_RR.
    switch (s.status) {
    case kW5100SnSrMacRaw:
    case kW5100SnSrIpRaw:
    case kW5100SnSrEstablished:
    case kW5100SnSrCloseWait:   // half-closed: our direction still sends
    case kW5100SnSrUdp:
        break;
    default:
        return;
    }

    const uint16_t mask = static_cast<uint16_t>(size - 1);

    // Pointers as the guest keeps them, offsets masked — see stagedTxBytes()
    // for the two conventions. `present` is the number of bytes the guest
    // staged; a SEND of exactly `transmitSize` bytes is legal and is what a
    // maximum-throughput driver does.
    const uint16_t rd = readNetworkWord(
        static_cast<uint16_t>(s.registerAddress + kW5100SnTxRd0));
    const uint16_t wr = readNetworkWord(
        static_cast<uint16_t>(s.registerAddress + kW5100SnTxWr0));
    const uint16_t present = stagedTxBytes(rd, wr, size);

    const uint16_t base = s.transmitBase;
    std::vector<uint8_t> data;
    data.reserve(present);
    for (uint16_t k = 0; k < present; ++k) {
        const uint16_t offset = static_cast<uint16_t>((rd + k) & mask);
        data.push_back(mem(static_cast<uint16_t>(base + offset)));
    }

    // The read pointer catches up with the write pointer ([B] WIZnet W5100 errata
    // v2.6 p. 2, text: equal once "a transmission process was completed") — in the guest's own
    // unmasked counter space, so its next `wr = read(Sn_TX_WR); wr += len`
    // still describes the same ring position we do.
    setMem(static_cast<uint16_t>(s.registerAddress + kW5100SnTxRd0), indexByte(wr, 8));
    setMem(static_cast<uint16_t>(s.registerAddress + kW5100SnTxRd1), indexByte(wr, 0));

    bool accepted = true;
    switch (s.status) {
    case kW5100SnSrMacRaw:      sendDataMacRaw(data);      break;
    case kW5100SnSrIpRaw:       sendDataIpRaw(i, data);    break;
    default:                    accepted = sendDataToSocket(i, data); break;
    }

    // [C] ioLibrary socket.c @ 86f8d55b: sendto() waits for SEND_OK before it returns (:1062),
    // TCP send() before its NEXT SEND (:655-673). [B] data sheet v1.2.8 § 4.2 p. 29: set "if
    // send operation is completed". Not the peer's ACK: [A] W5500, cable cut, forum.wiznet.io/t/4651
    // (SEND_OK rose for about 14 SENDs; Sn_TX_FSR follows the ACK). [F] the W5100 itself: the same
    // test on a card. Here SEND_OK is immediate, a host-side tail in pendingTx counting as sent.
    if (accepted && sockets_[i].status != kW5100SnSrClosed)
        raiseSocketIrq(i, kW5100SnIrSendOk);
}

// [D] AppleWin `Uthernet2.cpp:812-842` @ d3c98bae
bool W5100Device::sendDataToSocket(size_t i, const std::vector<uint8_t>& data)
{
#if !POM2_HAS_SOCKETS
    (void)i; (void)data;
    return true;
#else
    Socket& s = sockets_[i];
    if (!s.isOpen() || data.empty()) return true;

    // Ignored for a connected TCP socket, so the same code serves both.
    const uint32_t destinationAddress =
        readAddress(static_cast<uint16_t>(s.registerAddress + kW5100SnDipr0));
    uint16_t port;
    const uint8_t portBytes[2] = {
        mem(static_cast<uint16_t>(s.registerAddress + kW5100SnDport0)),
        mem(static_cast<uint16_t>(s.registerAddress + kW5100SnDport1))
    };
    std::memcpy(&port, portBytes, 2);

    // The SAME destination policy CONNECT applies, because UDP is the other
    // half of the same escape: a datagram to 127.0.0.1:6503 reaches the AI
    // control server exactly as a stream would, and no CONNECT was needed to
    // get there. TCP has already been through the gate at CONNECT time and its
    // destination registers no longer steer anything (the 4-tuple is fixed by
    // the host socket), so this is the UDP path's own check.
    if (s.status == kW5100SnSrUdp) {
        const DestinationVerdict verdict =
            checkDestination(destinationAddress, allowLoopback_);
        if (!verdict.allowed) {
            if (firstWarning(static_cast<WarnCause>(kWarnDatagramRefused + verdict.kind)))
                log().warn("W5100", "socket " + std::to_string(i) + ": datagram to " +
                           dottedQuad(destinationAddress) + " refused — " + verdict.reason + kSaidOnce);
            // ONE datagram, not the socket: an undeliverable one is TIMEOUT
            // with Sn_SR still SOCK_UDP. Closing it here made the next SEND
            // a no-op on a CLOSED socket, and ioLibrary's sendto() — TIMEOUT
            // already cleared — then waited for a SEND_OK for ever.
            raiseSocketIrq(i, kW5100SnIrTimeout);
            return false;
        }
    }

    // TCP is a stream: whatever the non-blocking send does not take NOW
    // must be kept and retried (poll() flushes pendingTx), or the bytes
    // silently vanish mid-stream while the guest believes they were sent —
    // the TX ring was already freed when SEND completed. UDP keeps the
    // fire-and-forget path: dropping a datagram on EAGAIN is legal, and
    // queueing datagrams here would fuse their boundaries.
    const bool isTcp = (s.status != kW5100SnSrUdp);
    if (isTcp && !s.pendingTx.empty()) {
        s.pendingTx.insert(s.pendingTx.end(), data.begin(), data.end());
        flushPendingTx(i);
        return true;
    }

    // sendToSocket, not ::sendto: MSG_NOSIGNAL where the platform has it,
    // paired with the SO_NOSIGPIPE armed at creation where it does not.
    // A UDP SEND goes out in datagrams of 1472 bytes at most (header, "Known limits").
    size_t from = 0, mss = isTcp ? data.size() : 1472;
    auto sent = s.host->send(data.data(), std::min(data.size(), mss), destinationAddress, port, W5100SendMode::Addressed);
    while (!isTcp && sent.status == W5100IoStatus::Ok && data.size() - from > mss) {
        bytesSent_ += static_cast<uint64_t>(sent.bytes);
        from += mss;
        sent = s.host->send(data.data() + from, std::min(data.size() - from, mss), destinationAddress, port, W5100SendMode::Addressed);
    }
    if (sent.status == W5100IoStatus::Ok) {
        bytesSent_ += static_cast<uint64_t>(sent.bytes);
        // A short send is not an error on TCP: keep the tail so flushPendingTx
        // can finish it. Dropping it silently corrupted the stream.
        if (isTcp && sent.bytes < data.size())
            s.pendingTx.assign(data.begin() + static_cast<long>(sent.bytes),
                               data.end());
    } else if (sent.status == W5100IoStatus::WouldBlock) {
        if (isTcp) s.pendingTx = data;
    } else if (sent.status == W5100IoStatus::Discarded) {
        // One datagram, not the socket. [B] W5100 data sheet v1.2.8 p. 55
        // (page image): "Timeout occurs if remote peer does not exist".
        raiseSocketIrq(i, kW5100SnIrTimeout);
        return false;
    } else if (sent.status == W5100IoStatus::EarlierRefused) {
        // An earlier datagram's ICMP answer: SEND_OK stands. [B] v1.2.8 p. 22
        // (page image) reports it in IR bit 6 UNREACH + UIPR/UPORT, which
        // POM2 does not model.
    } else {
        clearSocket(i);
        // clearSocket zeroed Sn_IR, and a CLOSED socket gets no SEND_OK:
        // ioLibrary's sendto() polls Sn_IR and spun for ever. TCP says it too
        // since 2026-12-23: [B] data sheet v1.2.8 § 4.2 Sn_IR p. 29, TIMEOUT
        // in "data transmission". A reset met while RECEIVING raises
        // DISCON (receiveOnePacketFromSocket).
        raiseSocketIrq(i, kW5100SnIrTimeout);
    }
    return true;
#endif
}

void W5100Device::flushPendingTx(size_t i)
{
#if !POM2_HAS_SOCKETS
    (void)i;
#else
    Socket& s = sockets_[i];
    if (s.pendingTx.empty() || !s.host) return;
    // If the connection dies first: TIMEOUT, as in sendDataToSocket — and [B]
    // data sheet v1.2.8 § 4.2 Sn_CR DISCON p. 27 (page image), for a DISCON waiting on this tail:
    // "If connection termination is failed, Timeout interrupt will occur."

    // Stream mode: this is a connected socket and the tail was already
    // accepted from the guest, so it must NOT be re-addressed.
    const auto sent = s.host->send(s.pendingTx.data(), s.pendingTx.size(),
                                  0, 0, W5100SendMode::Stream);
    if (sent.status == W5100IoStatus::Ok && sent.bytes > 0) {
        bytesSent_ += static_cast<uint64_t>(sent.bytes);
        s.pendingTx.erase(
            s.pendingTx.begin(),
            s.pendingTx.begin() + static_cast<long>(sent.bytes));
    } else if (sent.status == W5100IoStatus::Failed) {
        clearSocket(i);
        raiseSocketIrq(i, kW5100SnIrTimeout);
        return;
    }
    // A peer that has not taken a megabyte is not coming back; an honest
    // dead connection beats an unbounded host-side queue.
    constexpr size_t kMaxPendingTx = 1u << 20;
    if (s.pendingTx.size() > kMaxPendingTx) {
        log().warn("W5100", "socket " + std::to_string(i) +
                            ": peer stalled with >1 MiB unsent — closing");
        clearSocket(i);
        raiseSocketIrq(i, kW5100SnIrTimeout);
    }
#endif
}

void W5100Device::sendDataMacRaw(const std::vector<uint8_t>& data)
{
    // MACRAW hands the backend a complete Ethernet frame verbatim.
    if (!backend_ || data.empty()) return;
    backend_->transmit(data.data(), static_cast<int>(data.size()));
    bytesSent_ += data.size();
}

// [D] AppleWin `Uthernet2.cpp:772-793` @ d3c98bae
void W5100Device::sendDataIpRaw(size_t i, const std::vector<uint8_t>& payload)
{
    if (!backend_ || payload.empty()) return;

    const Socket& s = sockets_[i];
    const uint8_t ttl = mem(static_cast<uint16_t>(s.registerAddress + kW5100SnTtl));
    const uint8_t tos = mem(static_cast<uint16_t>(s.registerAddress + kW5100SnTos));
    const uint8_t protocol = mem(static_cast<uint16_t>(s.registerAddress + kW5100SnProto));
    const uint32_t source = readAddress(kW5100Sipr0);
    const uint32_t dest = readAddress(
        static_cast<uint16_t>(s.registerAddress + kW5100SnDipr0));

    MacAddress sourceMac{};
    const std::array<uint8_t, 6> ourMac = macAddress();
    std::memcpy(sourceMac.b, ourMac.data(), 6);

    MacAddress destinationMac{};
    macForAddress(dest, destinationMac);

    const std::vector<uint8_t> frame = createEth2Frame(
        payload, sourceMac, destinationMac, ttl, tos, protocol, source, dest);

    backend_->transmit(frame.data(), static_cast<int>(frame.size()));
    bytesSent_ += payload.size();
}

// ── ARP + DNS ─────────────────────────────────────────────────────────

// [D] AppleWin `Uthernet2.cpp:1487-1525` @ d3c98bae
void W5100Device::macForAddress(uint32_t ipv4, MacAddress& out)
{
    const auto it = arpCache_.find(ipv4);
    if (it != arpCache_.end()) { out = it->second; return; }

    MacAddress mac{};
    const uint32_t source = readAddress(kW5100Sipr0);

    if (ipv4 == source) {
        const std::array<uint8_t, 6> ourMac = macAddress();
        std::memcpy(mac.b, ourMac.data(), 6);
    } else {
        // Broadcast is both the correct answer for 255.255.255.255 and
        // the right fallback while a real card's ARP is outstanding.
        std::memset(mac.b, 0xFF, sizeof(mac.b));
        const uint32_t subnet = readAddress(kW5100Subr0);
        const uint32_t hostMask = ~subnet;
        // A local directed broadcast also uses the Ethernet broadcast
        // address. /31 and /32 have no broadcast host number.
        const bool localBroadcast =
            (hostMask & (hostMask - 1)) != 0 &&
            (ipv4 & subnet) == (source & subnet) &&
            (ipv4 & hostMask) == hostMask;
        if (ipv4 != 0xFFFFFFFFu && !localBroadcast && backend_) {
            if ((ipv4 & subnet) == (source & subnet)) {
                backend_->resolveMac(ipv4, mac);          // same subnet
            } else {
                const uint32_t gateway = readAddress(kW5100Gar0);
                backend_->resolveMac(gateway, mac);       // via the router
            }
        }
    }

    // Capped like dnsCache_ next door, and for the same reason: a guest doing
    // an IPRAW subnet or ICMP sweep — an ordinary Apple II network-utility
    // workload — inserts one node per destination address it ever touches, and
    // nothing here evicts. Clearing wholesale rather than evicting one entry
    // also lets a peer that only became resolvable later pick up a real
    // destination MAC, instead of keeping the broadcast fallback that a single
    // early miss cached for the rest of the session.
    if (arpCache_.size() >= 512) arpCache_.clear();
    arpCache_[ipv4] = mac;
    out = mac;
}

// [D] AppleWin `Uthernet2.cpp:1012-1037` @ d3c98bae, but async — see kDnsWaitMs in the header for
// why a plain blocking getaddrinfo() is not acceptable here.
void W5100Device::resolveDns(size_t i)
{
    Socket& s = sockets_[i];
    const uint16_t diprAddress =
        static_cast<uint16_t>(s.registerAddress + kW5100SnDipr0);

    // 0.0.0.0 is how this extension signals "resolution failed".
    for (int b = 0; b < 4; ++b)
        setMem(static_cast<uint16_t>(diprAddress + b), 0x00);

    const uint8_t length = mem(static_cast<uint16_t>(
        s.registerAddress + kW5100SnDnsNameLen));
    if (length == 0 || length > kW5100SnDnsNameCpty) return;

    std::string name;
    name.reserve(length);
    for (uint8_t k = 0; k < length; ++k) {
        name.push_back(static_cast<char>(mem(static_cast<uint16_t>(
            s.registerAddress + kW5100SnDnsNameBegin + k))));
    }

    // BEFORE the lookup and before the name reaches any log line — see
    // isValidHostname(). DIPR is already 0.0.0.0 above, which is the
    // "resolution failed" answer the guest's driver is written to see.
    if (!isValidHostname(name)) {
        if (firstWarning(kWarnDnsName))
            log().warn("W5100", "socket " + std::to_string(i) + ": virtual-DNS name rejected (" +
                       std::to_string(name.size()) + " bytes, not a hostname)" + kSaidOnce);
        return;
    }

    // The lookup, its cache, the bounded wait and the in-flight cap all live
    // in W5100NameResolver now. What stays here is the part that IS the chip:
    // reading the name out of the socket's DNS registers above, and writing
    // the answer into DIPR below.
    // Injected, not constructed: the resolver owns worker threads, and a
    // device may not reach into the runtime for those. With none, virtual DNS
    // is simply unavailable — the same answer the WASM build gives.
    if (!resolver_) {
        if (firstWarning(kWarnNoResolver))
            log().warn("W5100", std::string("virtual DNS is unavailable (no resolver)") + kSaidOnce);
        return;
    }
    const auto answer = resolver_->resolve(name, kDnsWaitMs);
    if (answer.status != W5100Resolver::Status::Resolved) {
        if (answer.status == W5100Resolver::Status::Failed && firstWarning(kWarnDnsFailed))
            log().warn("W5100", "could not resolve '" + name + "'" + kSaidOnce);
        // Pending and Refused already logged their own reason.
        return;
    }
    const uint32_t resolved = answer.address;


    const uint8_t* ip = reinterpret_cast<const uint8_t*>(&resolved);
    for (int b = 0; b < 4; ++b)
        setMem(static_cast<uint16_t>(diprAddress + b), ip[b]);
}

// ── Register decode ───────────────────────────────────────────────────

// [D] AppleWin `Uthernet2.cpp:1104-1152` @ d3c98bae
uint8_t W5100Device::readSocketRegister(uint16_t address)
{
    const size_t i = static_cast<size_t>((address >> 8) - 0x04);
    if (i >= kSocketCount) return 0;
    const uint8_t loc = static_cast<uint8_t>(address & 0xFF);

    switch (loc) {
    case kW5100SnSr:
        return sockets_[i].status;
    case kW5100SnIr:
        return sockets_[i].interrupt;
    case kW5100SnTxFsr0: return txFreeSizeRegister(i, 8);
    case kW5100SnTxFsr1: return txFreeSizeRegister(i, 0);
    // Reading the staged-size register also pulls data in (poll() receives
    // on its own too); the RECV it raises reaches /INT through the card.
    //
    // ONLY ON THE HIGH BYTE. Sn_RX_RSR is one 16-bit value read as two
    // accesses, and pulling on BOTH tore it: the high byte was computed from
    // the ring as it stood, then the low byte pulled ANOTHER packet in and was
    // computed from a longer ring, so the guest assembled a size that never
    // existed (high of N, low of N+M). Every W5100 driver reads high-then-low,
    // so the pull belongs to the first access of the pair. A guest that reads
    // only the low byte still makes progress: whatever the previous pull
    // staged is already counted.
    case kW5100SnRxRsr0: receiveOnePacket(i); return rxDataSizeRegister(i, 8);
    case kW5100SnRxRsr1: return rxDataSizeRegister(i, 0);
    default:
        return mem(address);
    }
}

// [D] AppleWin `Uthernet2.cpp:1233-1291` @ d3c98bae
void W5100Device::writeSocketRegister(uint16_t address, uint8_t value)
{
    const size_t i = static_cast<size_t>((address >> 8) - 0x04);
    if (i >= kSocketCount) return;
    const uint8_t loc = static_cast<uint8_t>(address & 0xFF);

    // Sn_DHAR is programmed before SEND_MAC; Sn_MSSR is the guest's TCP MSS
    // setting. Both are ordinary R/W socket registers, including on sockets
    // 1-3. Silently dropping their writes made readback contradict the chip.
    if ((loc >= kW5100SnDhar0 && loc <= kW5100SnDhar5) ||
        loc == kW5100SnMssr0 || loc == kW5100SnMssr1) {
        setMem(address, value);
        return;
    }

    switch (loc) {
    case kW5100SnMr:
        setMem(address, value);
        break;
    case kW5100SnCr:
        setCommandRegister(i, value);
        break;
    case kW5100SnIr:
        // Write-1-to-clear ([B] data sheet v1.2.8 § 4.2 p. 28). This is why Sn_IR is a real
        // byte and not a slot in the register file: the file's plain store
        // would let a driver's `Sn_IR = SEND_OK` acknowledgement SET the bit
        // it was trying to clear.
        sockets_[i].interrupt =
            static_cast<uint8_t>(sockets_[i].interrupt & ~value);
        break;
    case kW5100SnPort0:  case kW5100SnPort1:
    case kW5100SnDport0: case kW5100SnDport1:
    case kW5100SnDipr0:  case kW5100SnDipr0 + 1:
    case kW5100SnDipr0 + 2: case kW5100SnDipr3:
    case kW5100SnProto:  case kW5100SnTos: case kW5100SnTtl:
    case kW5100SnTxWr0:  case kW5100SnTxWr1:
    case kW5100SnRxRd0:  case kW5100SnRxRd1:
        setMem(address, value);
        break;
    default:
        // The virtual-DNS hostname area is the only other writable range.
        if (virtualDns_ && loc >= kW5100SnDnsNameLen) setMem(address, value);
        break;
    }
}

// [D] AppleWin `Uthernet2.cpp:1293-1332` @ d3c98bae
void W5100Device::setModeRegister(uint8_t value)
{
    if (value & kW5100MrRst) {
        reset(false);
    } else {
        modeRegister_ = value;
    }
}

void W5100Device::writeCommonRegister(uint16_t address, uint8_t value)
{
    if (address == kW5100Mr) {
        setModeRegister(value);
    } else if ((address >= kW5100Gar0  && address <= kW5100Gar3)  ||
               (address >= kW5100Subr0 && address <= kW5100Subr3) ||
               (address >= kW5100Shar0 && address <= kW5100Shar5) ||
               (address >= kW5100Sipr0 && address <= kW5100Sipr3)) {
        setMem(address, value);
        // Our own IP or MAC changing invalidates every cached ARP answer.
        arpCache_.clear();
    } else if (address == kW5100Rmsr) {
        setRxSizes(value);
    } else if (address == kW5100Tmsr) {
        setTxSizes(value);
    } else if (address == kW5100Ir) {
        // IR bits 0-3 (Sn_INT) are NOT clearable here — they mirror Sn_IR and
        // clear with it ([B] data sheet v1.2.8 § 4.1 "IR" pp. 22-23). The upper four (CONFLICT,
        // UNREACH, PPPoE, reserved) are write-1-to-clear and this model never
        // raises them, so the acknowledgement is simply accepted.
        setMem(address, static_cast<uint8_t>(mem(address) & ~(value & 0xF0)));
    } else if (address == kW5100Imr) {
        // Plain R/W mask ([B] data sheet v1.2.8 § 4.1 "IMR" p. 23). It gates /INT
        // (interruptAsserted; the card drives the slot IRQ), and a driver that writes
        // it and reads it back to confirm the chip is alive has to see its value.
        setMem(address, value);
    } else if (address == kW5100Rtr0 || address == kW5100Rtr1 ||
               address == kW5100Rcr) {
        // Retry time / count ([B] data sheet v1.2.8 § 4.1 RTR p. 23, RCR p. 24). Host TCP owns
        // retransmission here, so these change no behaviour — but they are
        // R/W registers and the WIZnet init sequence writes them, so dropping
        // the write made a driver that verifies its own setup give up before
        // it opened a socket.
        setMem(address, value);
    } else if (address == kW5100Pmagic ||
               (address == kW5100Ptimer && !virtualDns_)) {
        // PPPoE LCP magic number / echo period — R/W ([B] data sheet v1.2.8 § 4.1
        // p. 25) and inert here, PPPoE is not modelled. But while virtual DNS
        // is ON PTIMER is this card's extension MARKER (reads 0 = "the DNS extension
        // is present", [D] AppleWin `Uthernet2.cpp:32-37` @ d3c98bae), so a guest write
        // would silently turn the extension off from the software's point of
        // view while it kept working. Writable only when the extension is off.
        setMem(address, value);
    }
    // Everything else in the common range is read-only or reserved.
}

// [B] W5100 v1.2.8 MR p. 20, § 6.2 pp. 60-61; [D] `Uthernet2.cpp:1154-1183` @ d3c98bae
uint8_t W5100Device::readValueAt(uint16_t address)
{
    // Fold the >= $8000 mirror FIRST, exactly as writeValueAt does
    // ([B] Uthernet II manual p. 13). Masking only inside mem() further down
    // wrapped plain memory but let every range test below see the raw
    // address, so $8403 read back memory_[$0403] — always 0 — instead of
    // S0's status register, and $8426 never pulled a packet in.
    address &= kW5100MemMax;
    if (address == kW5100Mr) return modeRegister_;
    if (address == kW5100Ir) return interruptRegister();
    if (address == kW5100Ptimer && virtualDns_) return 0;
    if (address >= kW5100S0Base && address <= kW5100S3Max)
        return readSocketRegister(address);
    // Common registers, TX/RX buffers and everything else read straight
    // out of the array.
    return mem(address);
}

// [B] W5100 data sheet v1.2.8 § 4.1 "IR" pp. 22-23: bits 0-3 are Sn_INT, set while the matching socket's
// Sn_IR is non-zero and cleared with it — derived, never stored. The upper
// nibble (CONFLICT / UNREACH / PPPoE) is stored, and this model never sets it.
uint8_t W5100Device::interruptRegister() const
{
    uint8_t value = static_cast<uint8_t>(mem(kW5100Ir) & 0xF0);
    for (size_t i = 0; i < kSocketCount; ++i)
        if (sockets_[i].interrupt != 0) value |= static_cast<uint8_t>(1u << i);
    return value;
}

// [D] AppleWin `Uthernet2.cpp:1334-1354` @ d3c98bae
void W5100Device::writeValueAt(uint16_t address, uint8_t value)
{
    // Same >= $8000 mirror as readValueAt ([B] Uthernet II manual p. 13):
    // without the mask, writes up there fall past every range test below
    // and are silently dropped.
    address &= kW5100MemMax;
    if (address <= kW5100Uport1) {
        writeCommonRegister(address, value);
    } else if (address >= kW5100S0Base && address <= kW5100S3Max) {
        writeSocketRegister(address, value);
    } else if (address >= kW5100TxBase && address <= kW5100MemMax) {
        setMem(address, value);
    }
    // 0x0030-0x03FF and 0x0800-0x3FFF are reserved: writes are dropped.
}

uint8_t W5100Device::peekValueAt(uint16_t address) const
{
    address &= kW5100MemMax;        // same mirror as readValueAt
    if (address == kW5100Mr) return modeRegister_;
    if (address == kW5100Ir) return interruptRegister();
    if (address == kW5100Ptimer && virtualDns_) return 0;
    if (address >= kW5100S0Base && address <= kW5100S3Max) {
        const size_t i = static_cast<size_t>((address >> 8) - 0x04);
        const uint8_t loc = static_cast<uint8_t>(address & 0xFF);
        if (i < kSocketCount) {
            // Same values readValueAt would give, minus the packet pull.
            switch (loc) {
            case kW5100SnSr:     return sockets_[i].status;
            case kW5100SnIr:     return sockets_[i].interrupt;
            case kW5100SnTxFsr0: return txFreeSizeRegister(i, 8);
            case kW5100SnTxFsr1: return txFreeSizeRegister(i, 0);
            case kW5100SnRxRsr0: return rxDataSizeRegister(i, 8);
            case kW5100SnRxRsr1: return rxDataSizeRegister(i, 0);
            default: break;
            }
        }
    }
    return mem(address);
}

// [B] W5100 v1.2.8 MR AI p. 20, § 6.2 p. 61 — +1 on each IDM_DR access; [D]
// `Uthernet2.cpp:1185-1207` @ d3c98bae. The wrap is the card's (manual p. 12).
void W5100Device::autoIncrement()
{
    if (!(modeRegister_ & kW5100MrAi)) return;
    ++dataAddress_;
    // Wraps within each 8 KB buffer ([B] Uthernet II manual p. 12: $5FFF -> $4000,
    // $7FFF -> $6000; p. 13: $FFFF -> $E000; [C] ip65 apps/w5100.c relies on it).
    // [F] $DFFF -> $C000 is inferred: the manual names $FFFF, and says $8000 up
    // reads as $0000 up, so $DFFF is $5FFF's copy. Settled by: reading it back.
    const uint16_t low = static_cast<uint16_t>(dataAddress_ & (kW5100MemSize - 1));
    if (low == kW5100RxBase || low == 0)
        dataAddress_ = static_cast<uint16_t>(dataAddress_ - 0x2000);
}

uint8_t W5100Device::readData()
{
    const uint8_t value = readValueAt(dataAddress_);
    autoIncrement();
    return value;
}

void W5100Device::writeData(uint8_t value)
{
    writeValueAt(dataAddress_, value);
    autoIncrement();
}

// ── Per-tick servicing ────────────────────────────────────────────────

// [D] AppleWin `Uthernet2.cpp:269-306` (Socket::process) + `:1527-1534` @ d3c98bae
void W5100Device::poll()
{
    // Drain any DNS answer that arrived after its bounded wait expired.
    drainPendingDns();

    if (backend_) backend_->poll();

    // The raw modes receive on their own as well (NET-2, bug hunt 2026-11-01
    // round 2): a frame was staged only when the guest read Sn_RX_RSR, so the
    // mode-independent Sn_IR RECV (§ 4.2) never fired by itself and a raw
    // driver that waits on the interrupt waited for ever. One frame per
    // service, and only while every raw ring has room for the largest frame:
    // receiveOnePacketRaw takes a frame off the backend and drops it when it
    // does not fit, so pulling into a full ring here would throw away frames
    // the lazy RSR path used to leave queued until the guest drained.
    if (backend_) {
        bool raw = false, room = true;
        for (size_t i = 0; i < kSocketCount; ++i) {
            const uint8_t st = sockets_[i].status;
            if (st != kW5100SnSrMacRaw && st != kW5100SnSrIpRaw) continue;
            raw = true;
            // A 1 KB ring never holds the largest frame: empty is its room. A
            // frame too long for it is dropped, or no RECV would ever rise.
            const Socket& s = sockets_[i];
            const size_t most = s.receiveSize > s.headerSize ? size_t(s.receiveSize - s.headerSize) : 0;
            if (!ringHasRoomFor(i, std::min<size_t>(kMaxEthFrame, most))) room = false;
        }
        if (raw && room) receiveOnePacketRaw();
    }

#if POM2_HAS_SOCKETS
    for (size_t i = 0; i < kSocketCount; ++i) {
        // Retry TCP bytes the host socket refused earlier (short write /
        // EAGAIN) — see sendDataToSocket.
        if (!sockets_[i].pendingTx.empty()) flushPendingTx(i);
        if (sockets_[i].closeAfterTx && sockets_[i].pendingTx.empty()) {
            // The deferred half of DISCON: the tail is out, the FIN follows.
            // Raise DISCON as the immediate arm does — [B] W5100 datasheet
            // v1.2.8 § 4.2 pp. 28-29 Sn_IR bit 1, "set as '1' if connection
            // termination is requested or finished", and § 5.2.1.1's "First
            // method" waits on that bit. Closing here without it left such a
            // driver waiting for ever. After the clear, which zeroes Sn_IR.
            if (sockets_[i].host) sockets_[i].host->finish();
            clearSocket(i);
            raiseSocketIrq(i, kW5100SnIrDiscon);
        }

        Socket& s = sockets_[i];
        // The chip receives on its own: data, a peer's FIN (Sn_SR CLOSE_WAIT)
        // and a reset move Sn_SR / Sn_IR whether or not the guest reads
        // Sn_RX_RSR. Polled only on that read (AppleWin's lazy shape), a
        // driver that waits on the status or the RECV/DISCON interrupt
        // never saw the peer close or the data arrive.
        if (s.host && (s.status == kW5100SnSrEstablished || s.status == kW5100SnSrUdp))
            receiveOnePacketFromSocket(i);
        if (s.host && s.status == kW5100SnSrListen) {
            if (!allowLoopback_) {
                clearSocket(i);
                raiseSocketIrq(i, kW5100SnIrTimeout);
                continue;
            }
            uint32_t address = 0;
            uint16_t port = 0;
            const auto accepted = s.host->accept(address, port);
            if (accepted == W5100ConnectResult::Connected) {
                uint8_t ipBytes[4], portBytes[2];
                std::memcpy(ipBytes, &address, sizeof(ipBytes));
                std::memcpy(portBytes, &port, sizeof(portBytes));
                for (int n = 0; n < 4; ++n)
                    setMem(s.registerAddress + kW5100SnDipr0 + n, ipBytes[n]);
                for (int n = 0; n < 2; ++n)
                    setMem(s.registerAddress + kW5100SnDport0 + n, portBytes[n]);
                setSocketStatus(i, kW5100SnSrEstablished);
                raiseSocketIrq(i, kW5100SnIrCon);
            } else if (accepted == W5100ConnectResult::Failed) {
                clearSocket(i);
                raiseSocketIrq(i, kW5100SnIrTimeout);
            }
            continue;
        }
        if (!s.host || s.status != kW5100SnSrSynSent) continue;

        // Zero timeout: this runs on the emulation thread, so it polls and
        // returns. A refused connection has to reach us too, not just a
        // successful one — on Winsock that arrives through select()'s
        // exception set, which is why waitSocket() is not WSAPoll. See
        // SocketCompat.h.
        const auto poll = s.host->pollConnect();
        if (poll == W5100ConnectResult::InProgress)
            continue;

        if (poll == W5100ConnectResult::Connected) {
            setSocketStatus(i, kW5100SnSrEstablished);
            raiseSocketIrq(i, kW5100SnIrCon);
        } else {
            // Connection refused / unreachable — back to CLOSED, which is
            // what the guest polls SN_SR for, with TIMEOUT for the drivers
            // that poll Sn_IR instead ([B] data sheet v1.2.8 § 4.2 pp. 27, 29-30).
            clearSocket(i);
            raiseSocketIrq(i, kW5100SnIrTimeout);
        }
    }
#endif
}

void W5100Device::drainPendingDns()
{
    // CPU thread only, which is what keeps the resolver's cache lock-free.
    if (resolver_) resolver_->poll();
}

// ── Introspection ─────────────────────────────────────────────────────

W5100Device::SocketInfo W5100Device::socketInfo(size_t i) const
{
    SocketInfo info;
    if (i >= kSocketCount) return info;
    const Socket& s = sockets_[i];
    info.mode       = mem(static_cast<uint16_t>(s.registerAddress + kW5100SnMr));
    info.status     = s.status;
    info.localPort  = readNetworkWord(static_cast<uint16_t>(s.registerAddress + kW5100SnPort0));
    info.remotePort = readNetworkWord(static_cast<uint16_t>(s.registerAddress + kW5100SnDport0));
    info.remoteIp   = readAddress(static_cast<uint16_t>(s.registerAddress + kW5100SnDipr0));
    info.rxPending  = s.rxSize;
    info.txPending  = txDataSize(i);
    info.rxCapacity = s.receiveSize;
    info.txCapacity = s.transmitSize;
    info.hasHostSocket = s.host != nullptr;
    return info;
}

std::array<uint8_t, 6> W5100Device::macAddress() const
{
    std::array<uint8_t, 6> mac{};
    for (int i = 0; i < 6; ++i)
        mac[static_cast<size_t>(i)] = mem(static_cast<uint16_t>(kW5100Shar0 + i));
    return mac;
}

uint32_t W5100Device::localIp() const { return readAddress(kW5100Sipr0); }

// ── Snapshot / rewind ─────────────────────────────────────────────────

void W5100Device::appendSnapshotState(std::vector<uint8_t>& out) const
{
    putU32(out, kSnapMagic);
    putU16(out, kSnapVersion);

    out.push_back(modeRegister_);
    putU16(out, dataAddress_);
    // A zero in the register file now always comes from a stock write.
    // Keep its provenance even if the DNS overlay was enabled later.
    out.push_back(virtualDns_ && mem(kW5100Ptimer) != 0 ? 1 : 0);

    // Only the regions the datasheet defines — the reserved holes carry
    // nothing and would just bloat the rewind delta ([B] data sheet v1.2.8 § 2
    // p. 14; [D] AppleWin `Uthernet2.cpp:1563-1587` @ d3c98bae skips them too).
    out.insert(out.end(), memory_.begin(), memory_.begin() + (kW5100Uport1 + 1));
    out.insert(out.end(), memory_.begin() + kW5100S0Base,
                          memory_.begin() + (kW5100S3Max + 1));
    out.insert(out.end(), memory_.begin() + kW5100TxBase,
                          memory_.begin() + kW5100RxBase);
    out.insert(out.end(), memory_.begin() + kW5100RxBase,
                          memory_.begin() + kW5100MemSize);

    for (const Socket& s : sockets_) {
        putU16(out, s.rxWrite);
        putU16(out, s.rxSize);
        out.push_back(s.status);
    }

    putU64(out, bytesSent_);
    putU64(out, bytesReceived_);
}

void W5100Device::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    constexpr std::size_t kRegionCommon = kW5100Uport1 + 1;
    constexpr std::size_t kRegionSocket = (kW5100S3Max + 1) - kW5100S0Base;
    constexpr std::size_t kRegionTx     = kW5100RxBase - kW5100TxBase;
    constexpr std::size_t kRegionRx     = kW5100MemSize - kW5100RxBase;
    constexpr std::size_t kExpected =
        4 + 2 + 1 + 2 + 1 +
        kRegionCommon + kRegionSocket + kRegionTx + kRegionRx +
        kSocketCount * 5 + 16;

    if (len < kExpected) return;
    if (getU32(data) != kSnapMagic) return;
    if (getU16(data + 4) != kSnapVersion) return;

    // Live host sockets never survive a rewind — see the per-socket note
    // below — so drop them all before touching the register file.
    for (size_t i = 0; i < kSocketCount; ++i) clearSocket(i);

    std::size_t p = 6;
    modeRegister_ = data[p++];
    dataAddress_  = getU16(data + p); p += 2;
    // The saved flag identifies what the PTIMER byte meant at capture.
    // Only the user's live setting controls the extension.
    const bool savedDns = data[p++] != 0;

    std::memcpy(memory_.data(), data + p, kRegionCommon);            p += kRegionCommon;
    std::memcpy(memory_.data() + kW5100S0Base, data + p, kRegionSocket); p += kRegionSocket;
    std::memcpy(memory_.data() + kW5100TxBase, data + p, kRegionTx);     p += kRegionTx;
    std::memcpy(memory_.data() + kW5100RxBase, data + p, kRegionRx);     p += kRegionRx;

    // Buffer geometry is derived, not stored — rebuild it from the
    // register values we just restored.
    setRxSizes(memory_[kW5100Rmsr]);
    setTxSizes(memory_[kW5100Tmsr]);

    // [B] W5100 v1.2.8 p. 25. Preserve a guest-written PTIMER (even
    // zero) on the stock chip. Only a DNS marker needs translating.
    if (savedDns && !mem(kW5100Ptimer)) setMem(kW5100Ptimer, 0x28);

    for (size_t i = 0; i < kSocketCount; ++i) {
        Socket& s = sockets_[i];
        s.rxWrite = getU16(data + p); p += 2;
        s.rxSize  = getU16(data + p); p += 2;
        // Never trust a blob's ring cursors against the rebuilt geometry —
        // a stale/crafted snapshot could otherwise underflow the ring math.
        clampRingState(i);
        uint8_t status = data[p++];

        // A TCP connection or a UDP binding cannot be resurrected: the
        // peer moved on while the ring was rewound, and the fd is gone.
        // The raw modes carry no host state, so those do come back.
        if (status != kW5100SnSrMacRaw && status != kW5100SnSrIpRaw) {
            status = kW5100SnSrClosed;
            // ...and a CLOSED socket must not still be ADVERTISING the dead
            // connection's data. The restored register file carries the
            // snapshot's Sn_RX_RSR/Sn_TX_RD/Sn_TX_WR, so a guest that reads
            // Sn_SR, sees CLOSED, re-OPENs and then reads Sn_TX_FSR was told
            // part of its ring was still in flight and staged its request
            // behind bytes that will never leave. Zero the pointers, exactly
            // as OPEN does here and in [D] AppleWin `Uthernet2.cpp:997`, `:897-908` @ d3c98bae.
            resetRxTxBuffers(i);
        }
        setSocketStatus(i, status);
    }

    bytesSent_     = getU64(data + p); p += 8;
    bytesReceived_ = getU64(data + p);

    arpCache_.clear();
}

} // namespace pom2
