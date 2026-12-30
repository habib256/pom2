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

// Uthernet II / W5100 smoke test — pins the hardware-TCP model against
// AppleWin `source/Uthernet2.cpp` + `source/W5100.h` (MAME has no W5100
// device) and the WIZnet W5100 datasheet v1.2.8.
//
// The card is driven the way a 6502 driver would drive it: through the
// four-register indirect window on the slot's $C0nX space. Two transports
// are exercised:
//
//   * TCP — against a real loopback listener this test opens itself.
//     This is the path every period IRC / telnet / FTP client takes, and
//     it needs no NetworkBackend at all, which is the whole point of the
//     Uthernet II: it works with no libslirp and no privileges.
//   * MACRAW/IPRAW — against a LoopbackNetworkBackend, no real network.
//
// What this gates:
//
//   * Indirect-window decode — `Uthernet2.cpp:1411-1472`, `W5100.h:5-12`.
//     Only A0/A1 are decoded, so the four registers alias four times
//     across $C0nX; auto-increment follows MR bit 1 and wraps inside each
//     8 KB buffer rather than spilling into the next region.
//   * Power-on register values — `Uthernet2.cpp:1398-1408`. RTR = 0x07D0,
//     RCR = 8, RMSR/TMSR = 0x55, and PTIMER = 0 advertises virtual DNS.
//   * MR RST — `Uthernet2.cpp:1293-1302`. A soft reset clears registers
//     but preserves the indirect data address (Uthernet II manual p.10).
//   * RMSR/TMSR buffer carve — `Uthernet2.cpp:441-485`. 2-bit size codes
//     per socket, clamped at the end of the 8 KB region.
//   * A full TCP session: OPEN → CONNECT → SEND → RECV, with the ring
//     pointers moved the way a driver moves them
//     (`Uthernet2.cpp:844-895`, `:704-745`, `:520-547`).
//   * MACRAW framing — `Uthernet2.cpp:661-680`. The in-band length
//     INCLUDES the two length bytes.
//   * IPRAW subnet broadcast — the destination MAC is Ethernet broadcast,
//     while a regular address in the same subnet still resolves individually.
//   * Snapshot round-trip, including the rule that a live TCP socket must
//     come back CLOSED rather than pretending to still be connected.
//
// setAllowLoopback(true) EVERYWHERE BELOW, and it is not incidental. The chip
// refuses 127.0.0.0/8 by default: TCP/UDP run on host sockets, so a guest that
// could name loopback could reach the host's own private services — POM2's AI
// control server among them, which answers a loopback client with no Origin as
// if it were native. Every peer in this file IS on loopback, which is exactly
// the case a user who deliberately runs a local server opts into with the
// `uthernet_allow_loopback` setting, so the tests opt into it too.

#include "NetworkBackend.h"
#include "SlotBus.h"
#include "TestTimeScale.h"
#include "UthernetIICard.h"
#include "W5100HostSockets.h"
#include "W5100Device.h"

#include <arpa/inet.h>
#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <sys/resource.h>
#include <sys/socket.h>
#include <utility>
#include <unistd.h>
#include <vector>

namespace {

using pom2::UthernetIICard;

// $C0nX offsets. Only A0/A1 are decoded, so these are the canonical
// $C0n4-$C0n7 group reduced to its two significant bits.
constexpr uint8_t kMode   = 0x4;
constexpr uint8_t kAddrHi = 0x5;
constexpr uint8_t kAddrLo = 0x6;
constexpr uint8_t kData   = 0x7;

void setAddress(UthernetIICard& card, uint16_t addr)
{
    // Every driver sets IND first; without it there is no address port.
    const uint8_t mode = card.deviceSelectRead(kMode);
    if ((mode & pom2::kW5100MrInd) == 0)
        card.deviceSelectWrite(kMode, static_cast<uint8_t>(mode | pom2::kW5100MrInd));
    card.deviceSelectWrite(kAddrHi, static_cast<uint8_t>((addr >> 8) & 0xFF));
    card.deviceSelectWrite(kAddrLo, static_cast<uint8_t>(addr & 0xFF));
}

uint8_t readAt(UthernetIICard& card, uint16_t addr)
{
    setAddress(card, addr);
    return card.deviceSelectRead(kData);
}

void writeAt(UthernetIICard& card, uint16_t addr, uint8_t value)
{
    setAddress(card, addr);
    card.deviceSelectWrite(kData, value);
}

/// W5100 16-bit registers are big-endian.
void writeWordAt(UthernetIICard& card, uint16_t addr, uint16_t value)
{
    writeAt(card, addr, static_cast<uint8_t>((value >> 8) & 0xFF));
    writeAt(card, static_cast<uint16_t>(addr + 1), static_cast<uint8_t>(value & 0xFF));
}

uint16_t readWordAt(UthernetIICard& card, uint16_t addr)
{
    const uint8_t hi = readAt(card, addr);
    const uint8_t lo = readAt(card, static_cast<uint16_t>(addr + 1));
    return static_cast<uint16_t>((hi << 8) | lo);
}

uint16_t socketBase(size_t i)
{
    return static_cast<uint16_t>(pom2::kW5100S0Base + (i << 8));
}

/// A TCP listener on 127.0.0.1, port chosen by the kernel.
class LocalListener
{
public:
    LocalListener()
    {
        fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        assert(fd_ >= 0);
        int on = 1;
        ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;   // let the kernel pick
        assert(::bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
        assert(::listen(fd_, 1) == 0);

        socklen_t len = sizeof(addr);
        assert(::getsockname(fd_, reinterpret_cast<sockaddr*>(&addr), &len) == 0);
        port_ = ntohs(addr.sin_port);
    }

    ~LocalListener()
    {
        if (client_ >= 0) ::close(client_);
        if (fd_ >= 0) ::close(fd_);
    }

    uint16_t port() const { return port_; }

    /// Accept the pending connection, waiting up to `timeoutMs`.
    bool acceptOne(int timeoutMs)
    {
        pollfd pfd{ fd_, POLLIN, 0 };
        if (::poll(&pfd, 1, timeoutMs) <= 0) return false;
        // A test that reconnects accepts twice; do not leak the first fd.
        if (client_ >= 0) ::close(client_);
        client_ = ::accept(fd_, nullptr, nullptr);
        return client_ >= 0;
    }

    /// Read exactly `want` bytes, however many recv() calls that takes — a
    /// loopback TCP stream has no obligation to hand a kilobyte over in one.
    std::string readExactly(size_t want, int timeoutMs)
    {
        std::string out;
        std::vector<char> buf(want);
        for (int waited = 0; waited < timeoutMs && out.size() < want; waited += 5) {
            pollfd pfd{ client_, POLLIN, 0 };
            if (::poll(&pfd, 1, 5) <= 0) continue;
            const ssize_t n = ::recv(client_, buf.data(), want - out.size(), 0);
            if (n <= 0) break;
            out.append(buf.data(), static_cast<size_t>(n));
        }
        return out;
    }

    /// Read up to `max` bytes from the accepted client.
    std::string read(size_t max, int timeoutMs)
    {
        pollfd pfd{ client_, POLLIN, 0 };
        if (::poll(&pfd, 1, timeoutMs) <= 0) return {};
        std::vector<char> buf(max);
        const ssize_t n = ::recv(client_, buf.data(), buf.size(), 0);
        if (n <= 0) return {};
        return std::string(buf.data(), static_cast<size_t>(n));
    }

    void write(const std::string& s)
    {
        const ssize_t n = ::send(client_, s.data(), s.size(), 0);
        assert(n == static_cast<ssize_t>(s.size()));
    }

    /// Half-close: FIN our sending direction, keep reading. This is what
    /// a server that says "here's your data, now finish up" does.
    void shutdownWrite() { ::shutdown(client_, SHUT_WR); }

    /// Abort: SO_LINGER{on,0} makes close() send a RST instead of a FIN.
    /// Rate limiters, load balancers and NAT rebinds all do this, and it is
    /// what turns the guest's next write into an EPIPE.
    void closeAbruptly()
    {
        linger lg{ 1, 0 };
        ::setsockopt(client_, SOL_SOCKET, SO_LINGER, &lg, sizeof(lg));
        ::close(client_);
        client_ = -1;
    }

private:
    int      fd_     = -1;
    int      client_ = -1;
    uint16_t port_   = 0;
};

/// Wait for `done`, a millisecond between tries; only a hang reaches the bound.
template <typename F>
bool waitUntil(F done)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!done()) {
        if (std::chrono::steady_clock::now() >= end) return false;
        ::usleep(1000);
    }
    return true;
}

uint16_t freeLoopbackPort()
{
    LocalListener probe;              // closed on return: the port is free again
    return probe.port();
}

/// OPEN and LISTEN on a free loopback port; the port, or 0. Another process can
/// take one between the pick and the LISTEN: another is tried then. A chip
/// that cannot LISTEN fails on every port.
uint16_t listenOnFreePort(UthernetIICard& card, uint16_t base)
{
    for (int attempt = 0; attempt < 20; ++attempt) {
        const uint16_t port = freeLoopbackPort();
        writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrTcp);
        writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnPort0), port);
        writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
        writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrListen);
        if (readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) == pom2::kW5100SnSrListen)
            return port;
        writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrClose);
    }
    return 0;
}

/// This process's listening socket on `port` (the card's own), or -1.
int listeningFd(uint16_t port)
{
    for (int fd = 0; fd < 1024; ++fd) {
        // macOS does not answer SO_ACCEPTCONN: bound there, and no peer.
        sockaddr_in at{}, peer{};
        socklen_t size = sizeof(at), peerSize = sizeof(peer);
        if (::getsockname(fd, reinterpret_cast<sockaddr*>(&at), &size) == 0 &&
            at.sin_family == AF_INET && ntohs(at.sin_port) == port &&
            ::getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &peerSize) != 0) return fd;
    }
    return -1;
}

/// Give the card a chance to service its host sockets, up to `tries`
/// polling rounds with a short sleep between them.
void pumpCard(UthernetIICard& card, int tries = 200)
{
    for (int i = 0; i < tries; ++i) {
        card.advanceCycles(UthernetIICard::kPollIntervalCycles);
        if (i % 8 == 7) ::usleep(1000);
    }
}

// ── Tests ─────────────────────────────────────────────────────────────

void testPowerOnDefaults()
{
    UthernetIICard card(3);
    // The W5100 no longer builds its own host sockets — whoever plugs
    // the card injects them, as MainWindow does at plug time.
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    // Retry time 0x07D0 (200 ms) and retry count 8 — datasheet defaults.
    assert(readAt(card, pom2::kW5100Rtr0) == 0x07);
    assert(readAt(card, pom2::kW5100Rtr1) == 0xD0);
    assert(readAt(card, pom2::kW5100Rcr)  == 0x08);
    // 0x55 = 2 KB per socket in both directions.
    assert(readAt(card, pom2::kW5100Rmsr) == 0x55);
    assert(readAt(card, pom2::kW5100Tmsr) == 0x55);
    // PTIMER == 0 is how software detects the virtual-DNS extension.
    assert(card.chip().virtualDnsEnabled());
    assert(readAt(card, pom2::kW5100Ptimer) == 0x00);

    // ...and with the extension off it reads its hardware default.
    card.chip().setVirtualDnsEnabled(false);
    assert(readAt(card, pom2::kW5100Ptimer) == 0x28);

    // Every socket starts closed with 2 KB of each ring.
    for (size_t i = 0; i < pom2::W5100Device::kSocketCount; ++i) {
        const auto info = card.chip().socketInfo(i);
        assert(info.status == pom2::kW5100SnSrClosed);
        assert(info.rxCapacity == 2048);
        assert(info.txCapacity == 2048);
    }

    std::printf("  power-on defaults OK\n");
}

void testIndirectWindowDecode()
{
    UthernetIICard card(3);
    // The W5100 no longer builds its own host sockets — whoever plugs
    // the card injects them, as MainWindow does at plug time.
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    // Only A0/A1 are decoded: $C0n0 aliases MODE, $C0n1 aliases ADDR_HI,
    // and so on (`W5100.h:6`).
    card.deviceSelectWrite(0x0, pom2::kW5100MrAi);
    assert(card.chip().modeRegister() == pom2::kW5100MrAi);
    assert(card.deviceSelectRead(0x4) == pom2::kW5100MrAi);
    assert(card.deviceSelectRead(0xC) == pom2::kW5100MrAi);

    // Auto-increment on: consecutive data reads walk the address.
    setAddress(card, pom2::kW5100Rtr0);
    (void)card.deviceSelectRead(kData);
    assert(card.chip().dataAddress() == pom2::kW5100Rtr1);
    (void)card.deviceSelectRead(kData);
    assert(card.chip().dataAddress() == pom2::kW5100Rcr);

    // The window wraps inside each 8 KB buffer instead of spilling into
    // the next region (Uthernet II manual p.12 bottom).
    setAddress(card, static_cast<uint16_t>(pom2::kW5100RxBase - 1));
    (void)card.deviceSelectRead(kData);
    assert(card.chip().dataAddress() == pom2::kW5100TxBase);

    // The same wraps in the $8000-$FFFF mirror: $DFFF used to run into the
    // RX buffer at $E000, and $FFFF into the common registers.
    setAddress(card, static_cast<uint16_t>(0x8000 + pom2::kW5100RxBase - 1));
    (void)card.deviceSelectRead(kData);
    assert(card.chip().dataAddress() == 0x8000 + pom2::kW5100TxBase);
    setAddress(card, 0xFFFF);
    (void)card.deviceSelectRead(kData);
    assert(card.chip().dataAddress() == 0x8000 + pom2::kW5100RxBase);

    // Auto-increment off: the address is sticky.
    card.deviceSelectWrite(kMode, 0x00);
    setAddress(card, pom2::kW5100Rtr0);
    (void)card.deviceSelectRead(kData);
    assert(card.chip().dataAddress() == pom2::kW5100Rtr0);

    // [B] Uthernet II manual, schematic pp. 50-51: the slot RESET line
    // reaches the W5100's /RESET pin, so Ctrl-Reset is a HARDWARE reset of
    // the chip — and p. 10: "After a hardware reset the address pointer is
    // initialized to 0". (It is the SOFTWARE reset, MR bit 7, that leaves
    // the pointer alone.) This test asserted the opposite between
    // 2026-10-27 and 2026-11-01, pinning AppleWin's behaviour against the
    // manual. `docs/audits/parite-uthernet2-2026-11-01.md`.
    card.onReset();
    assert(card.chip().dataAddress() == 0 &&
           "Ctrl-Reset is a hardware reset: the address pointer returns to 0");
    setAddress(card, pom2::kW5100Rtr0);
    card.onPowerCycle();
    assert(card.chip().dataAddress() == 0);

    std::printf("  indirect window decode OK\n");
}

// With IND clear the ports are chip addresses $0000-$0003 (UthernetIICard.h,
// directBus): the address and data ports appear only once MR bit 0 is set.
void testDirectBusWithoutInd()
{
    UthernetIICard card(3);
    setAddress(card, pom2::kW5100Rtr0);
    card.deviceSelectWrite(kMode, pom2::kW5100MrRst);
    card.deviceSelectWrite(kAddrHi, 0x12);                      // GAR0
    card.deviceSelectWrite(kAddrLo, 0x34);                      // GAR1
    card.deviceSelectWrite(kData,   0x56);                      // GAR2
    assert(card.chip().dataAddress() == pom2::kW5100Rtr0);      // untouched
    assert(card.deviceSelectRead(kAddrHi) == 0x12 && card.deviceSelectRead(kData) == 0x56);
    card.deviceSelectWrite(kMode, pom2::kW5100MrInd | pom2::kW5100MrAi);
    assert(card.deviceSelectRead(kMode) == 0x03);
    assert(card.deviceSelectRead(kData) == 0x07);               // RTR0, at the kept address
    assert(readAt(card, 0x0001) == 0x12 && readAt(card, 0x0002) == 0x34 &&
           readAt(card, 0x0003) == 0x56);
    for (int reset = 0; reset < 2; ++reset) {                   // both resets clear IND
        if (reset == 0) card.onReset(); else card.onPowerCycle();
        assert(card.deviceSelectRead(kMode) == 0 && card.deviceSelectRead(kAddrLo) == 0);
        assert(readAt(card, pom2::kW5100Rtr0) == 0x07);
    }
    std::printf("  IND clear: the ports are MR and GAR0-GAR2\n");
}

void testSoftResetPreservesAddress()
{
    UthernetIICard card(3);
    // The W5100 no longer builds its own host sockets — whoever plugs
    // the card injects them, as MainWindow does at plug time.
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    writeAt(card, pom2::kW5100Sipr0, 192);
    setAddress(card, 0x4321);
    card.deviceSelectWrite(kMode, pom2::kW5100MrRst);

    // Registers cleared...
    assert(readAt(card, pom2::kW5100Sipr0) == 0);
    // ...but the indirect data address survives, per the manual. (readAt
    // above moved it, so check the chip directly after a fresh set.)
    UthernetIICard card2(3);
    // The W5100 no longer builds its own host sockets — whoever plugs
    // the card injects them, as MainWindow does at plug time.
    card2.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card2.chip().setAllowLoopback(true);
    setAddress(card2, 0x4321);
    card2.deviceSelectWrite(kMode, pom2::kW5100MrRst);
    assert(card2.chip().dataAddress() == 0x4321);

    std::printf("  MR RST OK\n");
}

void testBufferCarve()
{
    UthernetIICard card(3);
    // The W5100 no longer builds its own host sockets — whoever plugs
    // the card injects them, as MainWindow does at plug time.
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    // 0x00 = 1 KB to every socket; the top 4 KB of each region is unused.
    writeAt(card, pom2::kW5100Rmsr, 0x00);
    writeAt(card, pom2::kW5100Tmsr, 0x00);
    for (size_t i = 0; i < pom2::W5100Device::kSocketCount; ++i) {
        assert(card.chip().socketInfo(i).rxCapacity == 1024);
        assert(card.chip().socketInfo(i).txCapacity == 1024);
    }

    // 0x03 = socket 0 asks for the whole 8 KB; the rest get clamped to
    // nothing rather than running off the end of the region.
    writeAt(card, pom2::kW5100Rmsr, 0x03);
    assert(card.chip().socketInfo(0).rxCapacity == 8192);
    assert(card.chip().socketInfo(1).rxCapacity == 0);
    assert(card.chip().socketInfo(2).rxCapacity == 0);
    assert(card.chip().socketInfo(3).rxCapacity == 0);

    std::printf("  RMSR/TMSR carve OK\n");
}

void testTcpSession()
{
    LocalListener listener;
    UthernetIICard card(3);
    // The W5100 no longer builds its own host sockets — whoever plugs
    // the card injects them, as MainWindow does at plug time.
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    // Deliberately no NetworkBackend: TCP must work without one.
    assert(card.backend() == nullptr);

    constexpr size_t kSock = 0;
    const uint16_t base = socketBase(kSock);

    // Our IP, so the ARP/IPRAW helpers have something sane; irrelevant to
    // TCP, which goes straight out a host socket.
    writeAt(card, pom2::kW5100Sipr0, 127);
    writeAt(card, pom2::kW5100Sipr0 + 1, 0);
    writeAt(card, pom2::kW5100Sipr0 + 2, 0);
    writeAt(card, pom2::kW5100Sipr0 + 3, 1);

    // Socket 0 in TCP mode, local port 1234.
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrTcp);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnPort0), 1234);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) ==
           pom2::kW5100SnSrInit);

    // Destination = 127.0.0.1 : listener port.
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr0), 127);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr0 + 1), 0);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr0 + 2), 0);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr3), 1);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDport0),
                listener.port());

    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrConnect);

    // A non-blocking connect reports SYNSENT until poll() promotes it —
    // exactly what the real chip does while the handshake is in flight.
    assert(listener.acceptOne(2000));
    pumpCard(card);
    const uint8_t sr = readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr));
    assert(sr == pom2::kW5100SnSrEstablished);

    // ── SEND ──────────────────────────────────────────────────────────
    // Stage payload in the TX ring at the write pointer, advance
    // SN_TX_WR, then issue SEND (`Uthernet2.cpp:844-895`).
    const std::string outbound = "NICK pom2\r\n";
    const uint16_t txBase = pom2::kW5100TxBase;   // socket 0 starts here
    for (size_t i = 0; i < outbound.size(); ++i) {
        writeAt(card, static_cast<uint16_t>(txBase + i),
                static_cast<uint8_t>(outbound[i]));
    }
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxWr0),
                static_cast<uint16_t>(outbound.size()));
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrSend);

    const std::string received = listener.read(256, 2000);
    assert(received == outbound);

    // The read pointer caught up with the write pointer, so the free size
    // is back to the full ring.
    assert(readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxRd0)) ==
           outbound.size());
    assert(readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxFsr0)) == 2048);

    // ── RECV ──────────────────────────────────────────────────────────
    const std::string inbound = ":server 001 pom2 :Welcome\r\n";
    listener.write(inbound);

    // Reading SN_RX_RSR is what pulls data off the host socket — the
    // chip is polled, it has no interrupt line on this card.
    uint16_t pending = 0;
    waitUntil([&] {
        pending = readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnRxRsr0));
        return pending != 0;
    });
    assert(pending == inbound.size());

    // TCP has no in-band header, so the payload starts at SN_RX_RD.
    const uint16_t rxBase = pom2::kW5100RxBase;
    const uint16_t rxRd = readWordAt(card,
        static_cast<uint16_t>(base + pom2::kW5100SnRxRd0));
    std::string got;
    for (uint16_t i = 0; i < pending; ++i) {
        got.push_back(static_cast<char>(
            readAt(card, static_cast<uint16_t>(rxBase + ((rxRd + i) % 2048)))));
    }
    assert(got == inbound);

    // Advance the read pointer and RECV to re-sync the staged size.
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnRxRd0),
                static_cast<uint16_t>(rxRd + pending));
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrRecv);
    assert(readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnRxRsr0)) == 0);

    // ── CLOSE ─────────────────────────────────────────────────────────
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrClose);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) ==
           pom2::kW5100SnSrClosed);

    std::printf("  TCP session OK (sent %zu, received %zu bytes, no backend)\n",
                outbound.size(), inbound.size());
}

void testMacRaw()
{
    UthernetIICard card(3);
    // The W5100 no longer builds its own host sockets — whoever plugs
    // the card injects them, as MainWindow does at plug time.
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));

    constexpr size_t kSock = 0;   // MACRAW is socket 0 only on the W5100
    const uint16_t base = socketBase(kSock);

    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrMacRaw);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) ==
           pom2::kW5100SnSrMacRaw);

    // Build a frame addressed to our own MAC so the RX filter takes it.
    const std::array<uint8_t, 6> ourMac = card.chip().macAddress();
    std::vector<uint8_t> frame(64, 0);
    std::memcpy(frame.data(), ourMac.data(), 6);
    std::memcpy(frame.data() + 6, ourMac.data(), 6);
    frame[12] = 0x08; frame[13] = 0x06;   // ARP
    for (size_t i = 14; i < frame.size(); ++i) frame[i] = static_cast<uint8_t>(i);

    // Transmit through the ring: stage, advance SN_TX_WR, SEND.
    for (size_t i = 0; i < frame.size(); ++i)
        writeAt(card, static_cast<uint16_t>(pom2::kW5100TxBase + i), frame[i]);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxWr0),
                static_cast<uint16_t>(frame.size()));
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrSend);
    assert(raw->queued() == 1);

    // The loopback hands it straight back; reading SN_RX_RSR pulls it in.
    const uint16_t pending =
        readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnRxRsr0));
    // MACRAW's in-band length INCLUDES the two length bytes, so the ring
    // holds 2 + 64 bytes (`Uthernet2.cpp:661-680`).
    assert(pending == frame.size() + 2);

    const uint16_t rxBase = pom2::kW5100RxBase;
    const uint16_t declared = static_cast<uint16_t>(
        (readAt(card, rxBase) << 8) | readAt(card, static_cast<uint16_t>(rxBase + 1)));
    assert(declared == frame.size() + 2);

    for (size_t i = 0; i < frame.size(); ++i) {
        assert(readAt(card, static_cast<uint16_t>(rxBase + 2 + i)) == frame[i]);
    }

    // RECV is mode-independent (datasheet §5.2.3): the raw paths never raised
    // it, so the common IR stayed 0 and a guest IP stack that gates on the
    // bit discarded the frame it had just staged.
    assert((readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnIr)) &
            pom2::kW5100SnIrRecv) != 0 && "MACRAW receive must raise Sn_IR RECV");
    assert((readAt(card, pom2::kW5100Ir) & 0x01) != 0 &&
           "and the common IR must reflect socket 0");

    std::printf("  MACRAW OK (%zu-byte frame round-tripped)\n", frame.size());

    // NET-2: a frame arrives and the guest does NOT read Sn_RX_RSR — it waits
    // on the interrupt. The chip's own service must stage it and raise RECV;
    // only the RSR read used to.
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnIr), 0xFF);   // ack
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnRxRd0),
                static_cast<uint16_t>(frame.size() + 2));                   // consume
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrRecv);
    for (size_t i = 0; i < frame.size(); ++i)
        writeAt(card, static_cast<uint16_t>(pom2::kW5100TxBase + frame.size() + i), frame[i]);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxWr0),
                static_cast<uint16_t>(2 * frame.size()));
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrSend);
    assert(raw->queued() == 1);
    assert(!(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnIr)) & pom2::kW5100SnIrRecv));
    card.chip().poll();
    if (!(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnIr)) & pom2::kW5100SnIrRecv)) {
        std::printf("FAIL: a MACRAW frame waited for an Sn_RX_RSR read — RECV never "
                    "fired on its own\n");
        std::exit(1);
    }
    std::printf("  MACRAW frame staged by the chip's own service: OK\n");
}

// MACRAW exists on socket 0 only (datasheet Sn_MR); an OPEN elsewhere
// leaves the socket CLOSED.
void testMacRawOnlyOnSocketZero()
{
    UthernetIICard card(3);
    for (size_t i = 0; i < 4; ++i) {
        const uint16_t base = socketBase(i);
        writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrMacRaw);
        writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
        const uint8_t sr = readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr));
        assert(sr == (i == 0 ? pom2::kW5100SnSrMacRaw : pom2::kW5100SnSrClosed));
    }
    std::printf("  MACRAW only on socket 0 OK\n");
}

void testIpRawUsesBroadcastMacForSubnetBroadcast()
{
    UthernetIICard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));

    const uint8_t source[] = { 10, 0, 2, 15 };
    const uint8_t subnet[] = { 255, 255, 255, 0 };
    const uint8_t destination[] = { 10, 0, 2, 255 };
    for (int i = 0; i < 4; ++i) {
        writeAt(card, static_cast<uint16_t>(pom2::kW5100Sipr0 + i), source[i]);
        writeAt(card, static_cast<uint16_t>(pom2::kW5100Subr0 + i), subnet[i]);
    }

    const uint16_t base = socketBase(0);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrIpRaw);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnProto), 1);  // ICMP
    for (int i = 0; i < 4; ++i)
        writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr0 + i), destination[i]);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) ==
           pom2::kW5100SnSrIpRaw);

    const uint8_t payload[8] = { 8, 0, 0, 0, 0, 1, 0, 1 };
    for (size_t i = 0; i < sizeof(payload); ++i)
        writeAt(card, static_cast<uint16_t>(pom2::kW5100TxBase + i), payload[i]);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxWr0), sizeof(payload));
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrSend);
    assert(raw->queued() == 1);

    uint8_t frame[pom2::kMaxEthFrame]{};
    const int len = raw->receive(frame, sizeof(frame));
    assert(len >= 42);
    for (int i = 0; i < 6; ++i)
        assert(frame[i] == 0xFF && "subnet broadcast used a unicast MAC");
    assert(std::memcmp(frame + 30, destination, 4) == 0);

    // An ordinary address in the same subnet still resolves individually.
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr0 + 3), 42);
    for (size_t i = 0; i < sizeof(payload); ++i)
        writeAt(card, static_cast<uint16_t>(pom2::kW5100TxBase + sizeof(payload) + i),
                payload[i]);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxWr0),
                2 * sizeof(payload));
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrSend);
    assert(raw->receive(frame, sizeof(frame)) >= 42);
    const uint8_t expectedMac[6] = { 0x02, 0x00, 10, 0, 2, 42 };
    assert(std::memcmp(frame, expectedMac, sizeof(expectedMac)) == 0);
    std::printf("  IPRAW subnet broadcast uses Ethernet broadcast\n");
}

// The chip answers ARP for SIPR in hardware. The model never did, so a peer
// that learns the guest's MAC from ARP — libslirp, the only way it learns
// one — dropped every reply: an IPRAW ping saw 100 % loss (bug hunt
// 2026-10-23).
void testIpRawAnswersArpForSipr()
{
    UthernetIICard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    const uint8_t sipr[] = { 10, 0, 2, 15 };
    for (int i = 0; i < 4; ++i)
        writeAt(card, static_cast<uint16_t>(pom2::kW5100Sipr0 + i), sipr[i]);
    const uint16_t base = socketBase(1);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrIpRaw);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnProto), 1);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);

    // who-has 10.0.2.15 tell 10.0.2.2, from 52:55:0a:00:02:02.
    uint8_t req[60] = { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF, 0x52,0x55,10,0,2,2, 0x08,0x06,
                        0x00,0x01, 0x08,0x00, 6, 4, 0x00,0x01,
                        0x52,0x55,10,0,2,2, 10,0,2,2,
                        0,0,0,0,0,0, 10,0,2,15 };
    raw->transmit(req, sizeof req);
    // Received frames are pulled when the guest polls Sn_RX_RSR, as a ping
    // utility does while it waits for the echo reply.
    (void)readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnRxRsr0));

    uint8_t frame[pom2::kMaxEthFrame]{};
    const int len = raw->receive(frame, sizeof(frame));
    assert(len >= 42 && "no ARP reply for SIPR");
    const uint8_t asker[6] = { 0x52,0x55,10,0,2,2 };
    assert(std::memcmp(frame, asker, 6) == 0);
    assert(frame[12] == 0x08 && frame[13] == 0x06 && frame[21] == 0x02);
    assert(std::memcmp(frame + 28, sipr, 4) == 0);            // sender IP = SIPR
    assert(std::memcmp(frame + 32, asker, 6) == 0 &&
           std::memcmp(frame + 38, req + 28, 4) == 0);
    std::printf("  IPRAW: ARP for SIPR is answered\n");
}

// [B] W5100 data sheet v1.2.8 p. 5: no IP fragmentation. A fragment, first,
// middle or last, is not handed over as a whole datagram (dropping it is
// inferred); Don't Fragment alone is an ordinary datagram.
// A 1 KB ring cannot hold the largest Ethernet frame, and poll() asked for that
// room: the chip's own RECV never rose on such a socket (bug hunt 2026-12-30).
void testRawSocketWithASmallRingRaisesRecv()
{
    UthernetIICard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    writeAt(card, pom2::kW5100Rmsr, 0x00);                    // 1 KB each
    const uint16_t base = socketBase(0);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrMacRaw);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
    uint8_t frame[60];
    std::memset(frame, 0xFF, sizeof frame);
    raw->transmit(frame, sizeof frame);
    card.advanceCycles(20000);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnIr)) & pom2::kW5100SnIrRecv);
    std::printf("  MACRAW with a 1 KB ring raises RECV by itself\n");
}

void testIpRawTakesNoFragment()
{
    UthernetIICard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    const uint16_t base = socketBase(1);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrIpRaw);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnProto), 1);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
    const uint16_t rsr = static_cast<uint16_t>(base + pom2::kW5100SnRxRsr0);

    uint8_t f[60]{};
    std::memcpy(f, UthernetIICard::kDefaultMac.data(), 6);
    f[12] = 0x08; f[14] = 0x45; f[17] = 46; f[22] = 64; f[23] = 1;   // 26 bytes of ICMP
    f[26] = 10; f[29] = 2; f[30] = 10; f[33] = 15;
    const auto arrives = [&](uint16_t flagsFragment) {
        f[20] = static_cast<uint8_t>(flagsFragment >> 8);
        f[21] = static_cast<uint8_t>(flagsFragment);
        raw->transmit(f, sizeof f);
        (void)readAt(card, rsr);
        return readWordAt(card, rsr);
    };
    assert(arrives(0x2000) == 0 && "first fragment");
    assert(arrives(0x20B9) == 0 && "middle fragment");
    assert(arrives(0x00B9) == 0 && "last fragment");
    assert(arrives(0x4000) == 6 + 26 && "DF is not a fragment");
    std::printf("  IPRAW: a fragment is not a datagram\n");
}

void testSnapshotRoundTrip()
{
    LocalListener listener;
    UthernetIICard card(3);
    // The W5100 no longer builds its own host sockets — whoever plugs
    // the card injects them, as MainWindow does at plug time.
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    constexpr size_t kSock = 1;
    const uint16_t base = socketBase(kSock);

    // Something distinctive in the common registers...
    writeAt(card, pom2::kW5100Sipr0, 10);
    writeAt(card, pom2::kW5100Sipr0 + 1, 0);
    writeAt(card, pom2::kW5100Sipr0 + 2, 2);
    writeAt(card, pom2::kW5100Sipr0 + 3, 15);
    writeAt(card, pom2::kW5100Rmsr, 0x00);   // 1 KB per socket

    // ...and a live TCP socket.
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrTcp);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr0), 127);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr3), 1);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDport0), listener.port());
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrConnect);
    assert(listener.acceptOne(2000));
    pumpCard(card);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) ==
           pom2::kW5100SnSrEstablished);

    std::vector<uint8_t> blob;
    card.appendSnapshotState(blob);
    assert(!blob.empty());

    UthernetIICard restored(3);

    // The W5100 no longer builds its own host sockets — whoever plugs

    // the card injects them, as MainWindow does at plug time.

    restored.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    restored.chip().setAllowLoopback(true);
    restored.loadSnapshotState(blob.data(), blob.size());

    // Registers and buffer geometry come back...
    assert(readAt(restored, pom2::kW5100Sipr0) == 10);
    assert(readAt(restored, pom2::kW5100Sipr0 + 3) == 15);
    assert(restored.chip().socketInfo(kSock).rxCapacity == 1024);
    // ...but the TCP connection does NOT: the peer moved on while the
    // ring was rewound and the fd is gone, so the socket must report
    // CLOSED rather than pretend to be established.
    assert(restored.chip().socketInfo(kSock).status == pom2::kW5100SnSrClosed);
    assert(!restored.chip().socketInfo(kSock).hasHostSocket);

    // A foreign blob in this slot must be ignored, not misparsed.
    std::vector<uint8_t> foreign(blob.size(), 0xAB);
    UthernetIICard untouched(3);
    // The W5100 no longer builds its own host sockets — whoever plugs
    // the card injects them, as MainWindow does at plug time.
    untouched.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    untouched.chip().setAllowLoopback(true);
    untouched.loadSnapshotState(foreign.data(), foreign.size());
    assert(readAt(untouched, pom2::kW5100Sipr0) == 0);

    std::printf("  snapshot round-trip OK (%zu bytes)\n", blob.size());
}

// ── Bug-hunt pins (2026-07-28) ────────────────────────────────────────

/// Open a TCP socket 0 and connect it to `listener`. Returns the socket
/// register base. Shared plumbing for the hardening tests below.
uint16_t connectSocket0(UthernetIICard& card, LocalListener& listener)
{
    const uint16_t base = socketBase(0);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrTcp);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnPort0), 1234);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr0), 127);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr3), 1);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDport0),
                listener.port());
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrConnect);
    assert(listener.acceptOne(2000));
    pumpCard(card);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) ==
           pom2::kW5100SnSrEstablished);
    return base;
}

// Writing to a peer that has RESET the connection must not take POM2 down
// with it.
//
// SIGPIPE's default disposition is FATAL, and this is the ordinary shape of
// the retro web: the server answers, the server goes away, the guest writes
// again. The chip deliberately keeps sending in CLOSE_WAIT (our direction is
// still open, datasheet 5.2.1), so the second write lands on a socket the
// peer has already reset. Every other socket owner in POM2 arms SO_NOSIGPIPE
// / MSG_NOSIGNAL; this one did not, and the whole process died — no log line,
// no dialog, the emulated machine and any un-written-back disk simply gone.
//
// The assertion here is really "we are still running", which is why the test
// keeps writing after the peer is gone rather than checking a status byte.
void testSendAfterPeerResetSurvives()
{
    LocalListener listener;
    UthernetIICard card(3);
    // The W5100 no longer builds its own host sockets — whoever plugs
    // the card injects them, as MainWindow does at plug time.
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    const uint16_t base = connectSocket0(card, listener);

    listener.closeAbruptly();

    // Two rounds: the first write is often absorbed by the local send buffer
    // and only draws the RST; it is the second that used to kill us.
    const std::string msg = "GET / HTTP/1.0\r\n\r\n";
    for (int round = 0; round < 4; ++round) {
        const uint16_t txRd = readWordAt(card,
            static_cast<uint16_t>(base + pom2::kW5100SnTxRd0));
        for (size_t i = 0; i < msg.size(); ++i)
            writeAt(card, static_cast<uint16_t>(pom2::kW5100TxBase +
                        ((txRd + i) % 2048)), static_cast<uint8_t>(msg[i]));
        writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxWr0),
                    static_cast<uint16_t>(txRd + msg.size()));
        writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr),
                pom2::kW5100SnCrSend);
        pumpCard(card);
        ::usleep(2000);
    }

    // Reaching here at all is the point. The socket may be CLOSED or still
    // report CLOSE_WAIT depending on when the RST is observed — either is
    // fine, being alive is not optional.
    (void)readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr));
    std::printf("  ok: a write to a reset peer does not kill the process\n");
}

// A peer FIN is a half-close: the real chip parks in SOCK_CLOSE_WAIT
// ($1C) and still lets the guest SEND before DISCON (datasheet §5.2.1).
// Collapsing straight to CLOSED broke every drain-then-disconnect driver.
void testHalfCloseWait()
{
    LocalListener listener;
    UthernetIICard card(3);
    // The W5100 no longer builds its own host sockets — whoever plugs
    // the card injects them, as MainWindow does at plug time.
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    const uint16_t base = connectSocket0(card, listener);

    listener.shutdownWrite();
    // The FIN is noticed by the RSR pull (the chip is polled).
    uint8_t sr = 0;
    waitUntil([&] {
        readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnRxRsr0));
        sr = readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr));
        return sr == pom2::kW5100SnSrCloseWait;
    });
    assert(sr == pom2::kW5100SnSrCloseWait);

    // Our direction is still open: the guest's last words must arrive.
    const std::string bye = "QUIT :bye\r\n";
    const uint16_t txRd = readWordAt(card,
        static_cast<uint16_t>(base + pom2::kW5100SnTxRd0));
    for (size_t i = 0; i < bye.size(); ++i)
        writeAt(card, static_cast<uint16_t>(pom2::kW5100TxBase +
                    ((txRd + i) % 2048)), static_cast<uint8_t>(bye[i]));
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxWr0),
                static_cast<uint16_t>(txRd + bye.size()));
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrSend);
    assert(listener.read(256, 2000) == bye);

    // DISCON ends the session for real.
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrDiscon);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) ==
           pom2::kW5100SnSrClosed);

    // [B] W5100 data sheet v1.2.8 p. 30 (page image): in SOCK_CLOSED only OPEN
    // does anything, so a second DISCON raises no Sn_IR bit.
    const uint16_t snIr = static_cast<uint16_t>(base + pom2::kW5100SnIr);
    assert((readAt(card, snIr) & pom2::kW5100SnIrDiscon) != 0);
    writeAt(card, snIr, 0xFF);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrDiscon);
    assert(readAt(card, snIr) == 0 && "DISCON on a CLOSED socket is no operation");

    std::printf("  half-close OK (CLOSE_WAIT, SEND after FIN, DISCON)\n");
}

// Shrinking RMSR under staged data used to underflow the free-room
// arithmetic to ~64 K and corrupt the neighbouring sockets' rings; the
// ring state must be re-fitted to the new geometry instead.
void testRmsrShrinkUnderStagedData()
{
    LocalListener listener;
    UthernetIICard card(3);
    // The W5100 no longer builds its own host sockets — whoever plugs
    // the card injects them, as MainWindow does at plug time.
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    const uint16_t base = connectSocket0(card, listener);

    const std::string bulk(1500, 'x');
    listener.write(bulk);
    uint16_t pending = 0;
    waitUntil([&] {
        pending = readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnRxRsr0));
        return pending >= bulk.size();
    });
    assert(pending == bulk.size());          // 1500 staged in the 2 KB ring

    writeAt(card, pom2::kW5100Rmsr, 0x00);   // shrink every socket to 1 KB
    const uint16_t after = readWordAt(card,
        static_cast<uint16_t>(base + pom2::kW5100SnRxRsr0));
    assert(after <= 1024);                   // never 64 K of phantom bytes

    std::printf("  RMSR shrink under staged data OK (RSR %u <= 1024)\n", after);
}

// CONNECT outside TCP-INIT is ignored by the real chip. Accepting it on
// a UDP socket used to connect() the datagram fd, report ESTABLISHED and
// drop the 8-byte UDP RX header.
void testConnectGating()
{
    UthernetIICard card(3);
    // The W5100 no longer builds its own host sockets — whoever plugs
    // the card injects them, as MainWindow does at plug time.
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    const uint16_t base = socketBase(0);

    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrUdp);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnPort0), 4242);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) ==
           pom2::kW5100SnSrUdp);

    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr0), 127);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr3), 1);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDport0), 7);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrConnect);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) ==
           pom2::kW5100SnSrUdp);             // still UDP, not "established"

    // And a TCP CONNECT to DIPR 0.0.0.0 (this card's "DNS failed" marker)
    // must close, not reach 127.0.0.1 via Linux's connect(INADDR_ANY).
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrClose);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrTcp);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) ==
           pom2::kW5100SnSrInit);
    for (int b = 0; b < 4; ++b)
        writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr0 + b), 0);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrConnect);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) ==
           pom2::kW5100SnSrClosed);

    std::printf("  CONNECT gating OK (UDP ignored, 0.0.0.0 closes)\n");
}

// The >= $8000 mirror (Uthernet II manual p.13) must be read/write
// symmetric: writes through the mirror used to be silently dropped.
void testMirrorWriteSymmetry()
{
    UthernetIICard card(3);
    // The W5100 no longer builds its own host sockets — whoever plugs
    // the card injects them, as MainWindow does at plug time.
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    writeAt(card, static_cast<uint16_t>(0x8000 + pom2::kW5100TxBase + 0x123), 0xAB);
    assert(readAt(card, static_cast<uint16_t>(pom2::kW5100TxBase + 0x123)) == 0xAB);
    std::printf("  >= $8000 mirror write OK\n");
}

} // namespace

// ── Bug-hunt pins (2026-09-06) ────────────────────────────────────────

// A SEND of EXACTLY Sn_TX_FSR bytes must transmit all of them.
//
// Sn_TX_RD / Sn_TX_WR are free-running 16-bit counters and the ring size is
// the MASK used to turn one into an offset (datasheet §5.2.4). Masking before
// DIFFERENCING them collapses a completely full ring onto rd == wr — which
// reads as EMPTY — so this exact case transmitted nothing while still
// advancing Sn_TX_RD and reporting the ring free again. It is not an edge
// case: it is the stock WIZnet driver's maximum-throughput path, which polls
// Sn_TX_FSR and writes whatever it is told is available.
void testSendOfExactlyTheWholeRing()
{
    LocalListener listener;
    UthernetIICard card(3);
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    const uint16_t base = connectSocket0(card, listener);

    const uint16_t ring = card.chip().socketInfo(0).txCapacity;
    assert(ring == 2048);   // power-on carve
    assert(readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxFsr0)) == ring);

    // Fill the ring completely with a recognisable pattern.
    std::string outbound(ring, '\0');
    for (uint16_t i = 0; i < ring; ++i)
        outbound[i] = static_cast<char>('A' + (i % 26));
    for (uint16_t i = 0; i < ring; ++i)
        writeAt(card, static_cast<uint16_t>(pom2::kW5100TxBase + i),
                static_cast<uint8_t>(outbound[i]));

    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxWr0), ring);
    // The chip must agree the ring is FULL before the SEND, not empty.
    assert(readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxFsr0)) == 0);

    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrSend);
    // The tail may need a poll or two to clear a short write.
    pumpCard(card, 400);
    const std::string got = listener.readExactly(ring, 4000);
    assert(got.size() == ring);
    assert(got == outbound);

    std::printf("  full-ring SEND OK (%u bytes)\n", ring);
}

// A SEND the socket cannot dispatch must not consume the TX ring.
//
// SOCK_INIT is a TCP socket that is open but not connected — the state a
// driver is in between OPEN and the CONNECT completing. A SEND there used to
// fall through to `default: break` with Sn_TX_RD ALREADY advanced to
// Sn_TX_WR, so the staged bytes were freed and never went anywhere: the first
// request of every driver that fires CONNECT and SEND back to back, deleted.
void testSendInSockInitKeepsTheRing()
{
    LocalListener listener;
    UthernetIICard card(3);
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    const uint16_t base = socketBase(0);

    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrTcp);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) ==
           pom2::kW5100SnSrInit);

    const std::string request = "GET / HTTP/1.0\r\n\r\n";
    for (size_t i = 0; i < request.size(); ++i)
        writeAt(card, static_cast<uint16_t>(pom2::kW5100TxBase + i),
                static_cast<uint8_t>(request[i]));
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxWr0),
                static_cast<uint16_t>(request.size()));

    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrSend);
    // Untouched: the bytes are still staged, waiting for a connection.
    assert(readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxRd0)) == 0);
    assert(readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxFsr0)) ==
           2048 - request.size());

    // Now connect and SEND again — the request must arrive intact.
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr0), 127);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr3), 1);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDport0),
                listener.port());
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrConnect);
    assert(listener.acceptOne(2000));
    pumpCard(card);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrSend);
    assert(listener.readExactly(request.size(), 2000) == request);

    std::printf("  SEND in SOCK_INIT keeps the ring OK\n");
}

// Sn_IR exists, carries the datasheet's bits, and is write-1-to-clear.
//
// The register did not exist at all: reads returned 0 out of the register
// file and writes were dropped. WIZnet's own `send()` polls Sn_IR for SEND_OK
// and its `connect()` waits on CON or TIMEOUT, so both spun forever.
void testSocketInterruptRegister()
{
    LocalListener listener;
    UthernetIICard card(3);
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    const uint16_t base = connectSocket0(card, listener);
    const uint16_t ir   = static_cast<uint16_t>(base + pom2::kW5100SnIr);

    // CON was raised by the connect (datasheet §5.2.3).
    assert(readAt(card, ir) & pom2::kW5100SnIrCon);
    // And the common IR's Sn_INT bit follows it.
    assert(readAt(card, pom2::kW5100Ir) & 0x01);

    // Write-1-to-clear: acknowledging CON must CLEAR it, not set it.
    writeAt(card, ir, pom2::kW5100SnIrCon);
    assert((readAt(card, ir) & pom2::kW5100SnIrCon) == 0);
    assert((readAt(card, pom2::kW5100Ir) & 0x01) == 0);

    // A SEND raises SEND_OK.
    writeAt(card, pom2::kW5100TxBase, 'x');
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxWr0), 1);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrSend);
    assert(readAt(card, ir) & pom2::kW5100SnIrSendOk);
    writeAt(card, ir, pom2::kW5100SnIrSendOk);
    assert(readAt(card, ir) == 0);

    // Data arriving raises RECV.
    listener.write("hi");
    uint16_t pending = 0;
    waitUntil([&] {
        pending = readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnRxRsr0));
        return pending != 0;
    });
    assert(pending == 2);
    assert(readAt(card, ir) & pom2::kW5100SnIrRecv);

    // [B] W5100 datasheet v1.1.6 § 4.2, Sn_IR bit 2: RECV "is set as '1'
    // whenever W5100 receives data. And it is also set as '1' if received
    // data remains after execute CMD_RECV command." Consume ONE of the two
    // bytes and issue RECV: the bit must come back, because one byte is
    // still in the ring. POM2 raised it on arrival only, so a driver using
    // the datasheet's own "First method" (§ 5.2.1.1) stalled on data it
    // already had. `docs/audits/parite-uthernet2-2026-11-01.md`, constat 2.
    writeAt(card, ir, pom2::kW5100SnIrRecv);
    assert((readAt(card, ir) & pom2::kW5100SnIrRecv) == 0);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnRxRd0), 1);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrRecv);
    assert(readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnRxRsr0)) == 1);
    assert((readAt(card, ir) & pom2::kW5100SnIrRecv) != 0 &&
           "RECV is re-raised while data remains in the ring");

    // Drain the last byte: now RECV must stay down.
    writeAt(card, ir, pom2::kW5100SnIrRecv);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnRxRd0), 2);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrRecv);
    assert(readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnRxRsr0)) == 0);
    assert((readAt(card, ir) & pom2::kW5100SnIrRecv) == 0 &&
           "an empty ring does not re-raise RECV");

    // CLOSE clears the register with the socket.
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrClose);
    assert(readAt(card, ir) == 0);

    std::printf("  Sn_IR OK (CON / SEND_OK / RECV, write-1-to-clear)\n");
}

// NET-3 (bug hunt 2026-11-01 round 2): LISTEN probes whether something on
// this host already answers on the port, on the CPU thread under stateMutex.
// It was a BLOCKING connect(), and a listener whose accept backlog is full
// does not refuse — the SYN is dropped and the kernel retries for tens of
// seconds, machine and window frozen. Saturate a loopback listener's backlog,
// then LISTEN on its port: refused (the port is taken), and at once.
void testListenProbeIsBounded()
{
    int server = ::socket(AF_INET, SOCK_STREAM, 0);
    assert(server >= 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(::bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
    socklen_t length = sizeof(address);
    assert(::getsockname(server, reinterpret_cast<sockaddr*>(&address), &length) == 0);
    assert(::listen(server, 0) == 0);
    // Fill the backlog: connect until one does not complete within 100 ms.
    // Linux saturates a backlog of 0 at the second or third connect; macOS
    // rounds it up toward somaxconn (128) — up to 400 tries, bounded by the
    // descriptors this process may open. Unsaturated, the probe connects and
    // the assertions below still hold; only the hang is not exercised.
    std::vector<int> clients;
    bool saturated = false;
    for (int n = 0; n < 400 && !saturated; ++n) {
        int c = ::socket(AF_INET, SOCK_STREAM, 0);
        if (c < 0) break;   // out of descriptors
        ::fcntl(c, F_SETFL, ::fcntl(c, F_GETFL, 0) | O_NONBLOCK);
        clients.push_back(c);
        if (::connect(c, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) continue;
        pollfd pfd{ c, POLLOUT, 0 };
        saturated = ::poll(&pfd, 1, 100) == 0;
    }
    std::printf("  (loopback backlog %s after %zu connects)\n",
                saturated ? "saturated" : "never saturated", clients.size());

    UthernetIICard card(3);
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    const uint16_t base = socketBase(0);
    writeAt(card, base + pom2::kW5100SnMr, pom2::kW5100SnMrTcp);
    writeWordAt(card, base + pom2::kW5100SnPort0, ntohs(address.sin_port));
    writeAt(card, base + pom2::kW5100SnCr, pom2::kW5100SnCrOpen);
    const auto start = std::chrono::steady_clock::now();
    writeAt(card, base + pom2::kW5100SnCr, pom2::kW5100SnCrListen);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
    if (ms > 1000 * pom2test::timeScale()) {
        std::printf("FAIL: LISTEN's port probe blocked %lld ms on a saturated "
                    "backlog (the CPU thread, under stateMutex)\n",
                    static_cast<long long>(ms));
        std::exit(1);
    }
    assert(readAt(card, base + pom2::kW5100SnSr) == pom2::kW5100SnSrClosed &&
           "a port something on this host answers on is refused");
    for (int c : clients) ::close(c);
    ::close(server);
    std::printf("  LISTEN probe answered in %lld ms (backlog %s)\n",
                static_cast<long long>(ms), saturated ? "saturated" : "not saturated");
}

// Disabled inbound mode is a guest-visible failure, not a stuck INIT state.
void testListenIsAnHonestFailure()
{
    UthernetIICard card(3);
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(false);
    const uint16_t base = socketBase(0);

    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrTcp);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnPort0), 8080);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) ==
           pom2::kW5100SnSrInit);

    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrListen);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) ==
           pom2::kW5100SnSrClosed);
    assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnIr)) &
           pom2::kW5100SnIrTimeout);

    std::printf("  LISTEN answers SOCK_CLOSED + TIMEOUT\n");
}

void testListenAcceptsLocalConnection()
{
    UthernetIICard card(3);
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    const uint16_t base = socketBase(0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(listenOnFreePort(card, base));
    assert(address.sin_port != 0);
    int client = ::socket(AF_INET, SOCK_STREAM, 0);
    assert(client >= 0);
    assert(::connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
    assert(waitUntil([&] {
        card.chip().poll();
        return card.chip().socketInfo(0).status == pom2::kW5100SnSrEstablished;
    }));
    assert(readAt(card, base + pom2::kW5100SnIr) & pom2::kW5100SnIrCon);
    const char inbound[] = "guest server";
    assert(::send(client, inbound, sizeof(inbound), 0) == sizeof(inbound));
    uint16_t pending = 0;
    waitUntil([&] {
        pending = readWordAt(card, base + pom2::kW5100SnRxRsr0);
        return pending != 0;
    });
    assert(pending == sizeof(inbound));
    for (size_t n = 0; n < sizeof(inbound); ++n)
        assert(readAt(card, pom2::kW5100RxBase + n) == static_cast<uint8_t>(inbound[n]));
    const char outbound[] = "reply";
    for (size_t n = 0; n < sizeof(outbound); ++n)
        writeAt(card, pom2::kW5100TxBase + n, outbound[n]);
    writeWordAt(card, base + pom2::kW5100SnTxWr0, sizeof(outbound));
    writeAt(card, base + pom2::kW5100SnCr, pom2::kW5100SnCrSend);
    pollfd ready{client, POLLIN, 0};
    assert(::poll(&ready, 1, 30000) > 0);
    char reply[sizeof(outbound)]{};
    assert(::recv(client, reply, sizeof(reply), MSG_WAITALL) == sizeof(reply));
    assert(std::memcmp(reply, outbound, sizeof(reply)) == 0);
    ::close(client);
    writeAt(card, base + pom2::kW5100SnCr, pom2::kW5100SnCrClose);
    assert(!card.chip().socketInfo(0).hasHostSocket);
}

// One accept() that fails for want of a descriptor says nothing about the
// listening socket: the guest's server stays in LISTEN and takes a client
// once one is free. It was closed with TIMEOUT.
void testListenSurvivesAFailedAccept()
{
    UthernetIICard card(3);
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    const uint16_t base = socketBase(0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(listenOnFreePort(card, base));
    assert(address.sin_port != 0);
    int client = ::socket(AF_INET, SOCK_STREAM, 0);
    assert(client >= 0);
    assert(::connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);

    // connect() can return before the listener has the client to accept. Under
    // load the polls below then met an empty queue, and the client that came
    // after them filled the backlog of one: the second connect() timed out.
    // So: until the card's own listener reports it.
    pollfd queued{ listeningFd(ntohs(address.sin_port)), POLLIN, 0 };
    assert(queued.fd >= 0);
    assert(::poll(&queued, 1, 30000) > 0);
    // No descriptor at or above the limit can be made: the lowest free one
    // is the limit, so accept() answers EMFILE.
    const int lowestFree = ::dup(client);
    assert(lowestFree >= 0);
    ::close(lowestFree);
    rlimit saved{};
    assert(::getrlimit(RLIMIT_NOFILE, &saved) == 0);
    rlimit tight = saved;
    tight.rlim_cur = static_cast<rlim_t>(lowestFree);
    assert(::setrlimit(RLIMIT_NOFILE, &tight) == 0);
    for (int n = 0; n < 5; ++n) card.chip().poll();
    const auto during = card.chip().socketInfo(0).status;
    assert(::setrlimit(RLIMIT_NOFILE, &saved) == 0);
    assert(during == pom2::kW5100SnSrListen && "a failed accept() closed the listener");

    // macOS closes the client that met the failure: a second one calls.
    int second = ::socket(AF_INET, SOCK_STREAM, 0);
    assert(second >= 0);
    assert(::connect(second, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
    assert(waitUntil([&] {
        card.chip().poll();
        return card.chip().socketInfo(0).status == pom2::kW5100SnSrEstablished;
    }));
    ::close(second);
    ::close(client);
    std::printf("  LISTEN survives an accept() with no descriptor\n");
}

// POM2's own listening ports as CONFIGURED are off limits, not only their
// defaults (bug hunt 2026-12-04): with the loopback opt-in, a guest LISTEN on
// a moved, stopped AI control port would have answered the agent and been
// handed its X-POM2-Token. The same free port is taken once it is no longer
// one of POM2's.
void testListenRefusesConfiguredOwnPort()
{
    // Refused as POM2's own, then taken as anybody's: the same port. One that
    // another process took in between proves nothing, so another is tried.
    bool taken = false;
    for (int attempt = 0; attempt < 20 && !taken; ++attempt) {
        const uint16_t port = freeLoopbackPort();
        for (const bool own : { true, false }) {
            UthernetIICard card(3);
            card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
            card.chip().setAllowLoopback(true);
            card.chip().setOwnListenerPorts(own ? std::vector<uint16_t>{ 6503, port }
                                                : std::vector<uint16_t>{ 6503 });
            const uint16_t base = socketBase(0);
            writeAt(card, base + pom2::kW5100SnMr, pom2::kW5100SnMrTcp);
            writeWordAt(card, base + pom2::kW5100SnPort0, port);
            writeAt(card, base + pom2::kW5100SnCr, pom2::kW5100SnCrOpen);
            writeAt(card, base + pom2::kW5100SnCr, pom2::kW5100SnCrListen);
            const uint8_t sr = readAt(card, base + pom2::kW5100SnSr);
            if (own) {
                assert(sr == pom2::kW5100SnSrClosed && "a configured POM2 port is refused");
                assert(readAt(card, base + pom2::kW5100SnIr) & pom2::kW5100SnIrTimeout);
            } else {
                taken = sr == pom2::kW5100SnSrListen;
                writeAt(card, base + pom2::kW5100SnCr, pom2::kW5100SnCrClose);
            }
        }
    }
    assert(taken && "a port that is not POM2's is listened on");
    std::printf("  LISTEN refuses POM2's configured listener ports\n");
}

// A TCP client reconnecting from a FIXED Sn_PORT must succeed.
//
// Sn_PORT used to be bound on the host socket for TCP as well as UDP. Nothing
// unsolicited can reach a TCP CLIENT, so the bind bought nothing — and it cost
// every reconnect: a WIZnet driver picks one source port and re-OPENs with it,
// and the second bind fails EADDRINUSE while the previous 4-tuple sits in
// TIME_WAIT. Only datagram sockets claim Sn_PORT now.
void testFixedLocalPortReconnects()
{
    LocalListener listener;
    UthernetIICard card(3);
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    const uint16_t base = socketBase(0);

    for (int attempt = 0; attempt < 2; ++attempt) {
        writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr),
                pom2::kW5100SnMrTcp);
        // The SAME local port both times — that is the whole point.
        writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnPort0), 4242);
        writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr),
                pom2::kW5100SnCrOpen);
        writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr0), 127);
        writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDipr3), 1);
        writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDport0),
                    listener.port());
        writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr),
                pom2::kW5100SnCrConnect);
        assert(listener.acceptOne(2000));
        pumpCard(card);
        assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnSr)) ==
               pom2::kW5100SnSrEstablished);
        writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr),
                pom2::kW5100SnCrClose);
    }

    std::printf("  fixed Sn_PORT reconnect OK\n");
}

// The slot /IRQ (2026-12-22). [B] Uthernet II manual, schematic printed
// pp. 47-48 (PDF 50-51, page image): W5100 pin 56 /INT → INT_W → IC3 1G07 →
// INT → the connector's /IRQ. [B] W5100 data sheet v1.2.8 § 4.1 IR p. 22:
// "/INT signal retain low as long as any masked signal is set"; IMR p. 23.
// So the line is (IR & IMR) != 0, as a level, on the card's bus — it used
// to be latched and never driven.
void testSlotIrqFollowsIrAndImr()
{
    SlotBus bus;
    std::vector<std::pair<int, bool>> edges;
    bus.setIrqRouter([&edges](int slot, bool asserted) { edges.emplace_back(slot, asserted); });
    auto owned = std::make_unique<UthernetIICard>(4);
    UthernetIICard& plugged = *owned;
    plugged.setBackend(std::make_unique<pom2::LoopbackNetworkBackend>());
    bus.plug(4, std::move(owned));

    const uint16_t base = socketBase(0);
    assert(!plugged.slotIrqAsserted());
    writeAt(plugged, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrMacRaw);
    writeAt(plugged, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
    std::vector<uint8_t> frame(64, 0);
    const std::array<uint8_t, 6> mac = plugged.chip().macAddress();
    std::memcpy(frame.data(), mac.data(), 6);
    std::memcpy(frame.data() + 6, mac.data(), 6);
    frame[12] = 0x08; frame[13] = 0x06;
    for (size_t i = 0; i < frame.size(); ++i)
        writeAt(plugged, static_cast<uint16_t>(pom2::kW5100TxBase + i), frame[i]);
    writeWordAt(plugged, static_cast<uint16_t>(base + pom2::kW5100SnTxWr0),
                static_cast<uint16_t>(frame.size()));
    writeAt(plugged, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrSend);

    // SEND_OK is set and IR shows socket 0, but IMR is clear (its reset
    // value): no interrupt.
    assert(readAt(plugged, pom2::kW5100Ir) & 0x01);
    assert(!plugged.slotIrqAsserted() && edges.empty());

    // Unmask socket 0: the line goes low at once, and the bus hears it.
    writeAt(plugged, pom2::kW5100Imr, 0x01);
    assert(plugged.slotIrqAsserted());
    assert(edges.size() == 1 && edges[0].first == 4 && edges[0].second);

    // Unmask another socket only: released, though IR still has bit 0.
    writeAt(plugged, pom2::kW5100Imr, 0x02);
    assert(!plugged.slotIrqAsserted());
    writeAt(plugged, pom2::kW5100Imr, 0xEF);                  // the manual's "enable all"
    assert(plugged.slotIrqAsserted());

    // The handler acknowledges Sn_IR: IR's bit 0 clears with it, so does /INT.
    writeAt(plugged, static_cast<uint16_t>(base + pom2::kW5100SnIr), 0xFF);
    assert(readAt(plugged, pom2::kW5100Ir) == 0);
    assert(!plugged.slotIrqAsserted());

    // The looped-back frame arrives while the guest waits on the interrupt:
    // the card's own service pass raises RECV, and with it the line.
    for (int i = 0; i < 4 && !plugged.slotIrqAsserted(); ++i)
        plugged.advanceCycles(UthernetIICard::kPollIntervalCycles);
    assert(plugged.slotIrqAsserted() &&
           (readAt(plugged, static_cast<uint16_t>(base + pom2::kW5100SnIr)) & pom2::kW5100SnIrRecv));

    // Ctrl-Reset reaches the chip's /RESET: IMR and IR clear, the line lets go.
    plugged.onReset();
    assert(!plugged.slotIrqAsserted());
    assert(!edges.empty() && !edges.back().second);
    std::printf("  slot IRQ = (IR & IMR) != 0, a level, on the bus\n");
}

// RTR / RCR / IMR are R/W registers the WIZnet init sequence writes; dropping
// the write made a driver that reads its own setup back give up before it
// ever opened a socket (datasheet §5.1).
void testCommonRegisterWritesStick()
{
    UthernetIICard card(3);

    writeAt(card, pom2::kW5100Rtr0, 0x03);
    writeAt(card, pom2::kW5100Rtr1, 0xE8);
    writeAt(card, pom2::kW5100Rcr,  0x05);
    writeAt(card, pom2::kW5100Imr,  0x0F);
    assert(readAt(card, pom2::kW5100Rtr0) == 0x03);
    assert(readAt(card, pom2::kW5100Rtr1) == 0xE8);
    assert(readAt(card, pom2::kW5100Rcr)  == 0x05);
    assert(readAt(card, pom2::kW5100Imr)  == 0x0F);

    // PTIMER stays read-only while virtual DNS is on: it IS the extension's
    // detection flag (reads 0), and a guest write would turn the extension
    // off from software's point of view while it kept working.
    assert(readAt(card, pom2::kW5100Ptimer) == 0x00);
    writeAt(card, pom2::kW5100Ptimer, 0x28);
    assert(readAt(card, pom2::kW5100Ptimer) == 0x00);

    // [B] W5100 v1.2.8 p. 25. With the extension off, both PPP registers
    // belong to the guest. The example uses 200 * 25 ms = 5 seconds.
    card.chip().setVirtualDnsEnabled(false);
    for (uint8_t period : {200, 0}) {
        writeAt(card, pom2::kW5100Pmagic, 0xA6);
        writeAt(card, pom2::kW5100Ptimer, period);
        assert(readAt(card, pom2::kW5100Ptimer) == period);
        std::vector<uint8_t> blob;
        card.appendSnapshotState(blob);
        card.onReset();
        assert(readAt(card, pom2::kW5100Ptimer) == 0x28);
        assert(readAt(card, pom2::kW5100Pmagic) == 0);
        card.loadSnapshotState(blob.data(), blob.size());
        assert(readAt(card, pom2::kW5100Ptimer) == period);
        assert(readAt(card, pom2::kW5100Pmagic) == 0xA6);
        UthernetIICard withDns(3);
        withDns.loadSnapshotState(blob.data(), blob.size());
        assert(withDns.chip().virtualDnsEnabled());
        assert(readAt(withDns, pom2::kW5100Ptimer) == 0);
        assert(readAt(withDns, pom2::kW5100Pmagic) == 0xA6);
        std::vector<uint8_t> masked;
        withDns.appendSnapshotState(masked);
        withDns.chip().setVirtualDnsEnabled(false);
        assert(readAt(withDns, pom2::kW5100Ptimer) == period);
        card.onReset();
        card.loadSnapshotState(masked.data(), masked.size());
        assert(readAt(card, pom2::kW5100Ptimer) == period);
    }
    // Only the guest write changes. Keep the indirect address the same.
    std::vector<uint8_t> a, b;
    writeAt(card, pom2::kW5100Ptimer, 1);
    card.appendReplayWitness(a);
    writeAt(card, pom2::kW5100Ptimer, 2);
    card.appendReplayWitness(b);
    assert(a != b);
    std::printf("  RTR/RCR/IMR writes stick, PTIMER and PMAGIC survive rewind\n");
}

void testSocketDestinationMacAndMssWritesStick()
{
    UthernetIICard card(3);
    for (size_t socket = 0; socket < 4; ++socket) {
        const uint16_t base = socketBase(socket);
        for (uint8_t octet = 0; octet < 6; ++octet) {
            const auto addr = static_cast<uint16_t>(
                base + pom2::kW5100SnDhar0 + octet);
            const uint8_t macByte = static_cast<uint8_t>(0x10 * socket + octet);
            writeAt(card, addr, macByte);
            assert(readAt(card, addr) == macByte);
        }
        const auto ttl = static_cast<uint16_t>(base + pom2::kW5100SnTtl);
        assert(readAt(card, ttl) == 128);
        writeAt(card, ttl, 31);
        assert(readAt(card, ttl) == 31);
        const uint16_t mss = static_cast<uint16_t>(1200 + socket);
        writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMssr0), mss);
        assert(readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMssr0)) == mss);
    }

    // A chip reset must clear guest programming and reinstate defaults.
    card.chip().reset(false);
    for (size_t socket = 0; socket < 4; ++socket) {
        const uint16_t base = socketBase(socket);
        for (uint8_t octet = 0; octet < 6; ++octet)
            assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnDhar0 + octet)) == 0xFF);
        assert(readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMssr0)) == 0);
        assert(readAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTtl)) == 128);
    }
    std::printf("  Sn_DHAR and Sn_MSSR writes stick across all sockets\n");
}

// A restored socket is demoted to CLOSED — and must not still be ADVERTISING
// the dead connection's staged data, or the guest's next OPEN stages its
// request behind bytes that will never leave. And `virtualDns_` is a USER
// SETTING, so a snapshot must not carry it across.
void testRestoreClearsRingPointersAndKeepsTheDnsSetting()
{
    UthernetIICard card(3);
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    const uint16_t base = socketBase(0);

    // A socket with data staged in both directions, then snapshotted.
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnMr), pom2::kW5100SnMrUdp);
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
    writeWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxWr0), 700);
    assert(readWordAt(card, static_cast<uint16_t>(base + pom2::kW5100SnTxFsr0)) ==
           2048 - 700);

    std::vector<uint8_t> blob;
    card.appendSnapshotState(blob);

    UthernetIICard restored(3);
    restored.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    restored.chip().setAllowLoopback(true);
    // The user turned virtual DNS OFF in this session.
    restored.chip().setVirtualDnsEnabled(false);
    restored.loadSnapshotState(blob.data(), blob.size());

    assert(restored.chip().socketInfo(0).status == pom2::kW5100SnSrClosed);
    assert(readWordAt(restored, static_cast<uint16_t>(base + pom2::kW5100SnTxWr0)) == 0);
    assert(readWordAt(restored, static_cast<uint16_t>(base + pom2::kW5100SnTxRd0)) == 0);
    assert(readWordAt(restored, static_cast<uint16_t>(base + pom2::kW5100SnTxFsr0)) ==
           2048);
    // The setting survived the load — the blob did not vote on it.
    assert(!restored.chip().virtualDnsEnabled());
    assert(readAt(restored, pom2::kW5100Ptimer) == 0x28);

    std::printf("  CLOSED demotion clears the rings, DNS setting kept\n");
}


/// [B] W5100 datasheet v1.1.6 § 4.2, Sn_IR bit 1: DISCON "is set as '1' if
/// connection termination is requested or finished" — the guest's own DISCON
/// counts, not only a FIN from the peer. § 5.2.1.1's "First method" has the
/// driver wait on that bit to reach the CLOSED stage, and POM2 cleared Sn_IR
/// on the way through, so such a driver looped forever.
/// `docs/audits/parite-uthernet2-2026-11-01.md`, constat 3.
void testGuestDisconRaisesTheDisconBit()
{
    LocalListener listener;
    UthernetIICard card(3);
    card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
    card.chip().setAllowLoopback(true);
    const uint16_t base = connectSocket0(card, listener);
    const uint16_t ir   = static_cast<uint16_t>(base + pom2::kW5100SnIr);

    writeAt(card, ir, 0xFF);        // acknowledge everything the connect left
    writeAt(card, static_cast<uint16_t>(base + pom2::kW5100SnCr),
            pom2::kW5100SnCrDiscon);
    assert((readAt(card, ir) & pom2::kW5100SnIrDiscon) != 0 &&
           "the guest's own DISCON raises Sn_IR.DISCON");
    std::printf("  DISCON raises Sn_IR.DISCON\n");
}

/// [C] Spectranet ROM w5100_sockalloc.asm @ 320a1e5d (a real W5100) and WIZnet
/// ioLibrary socket.c:606 @ 86f8d55b: "Without a connection (INIT, LISTEN) the
/// chip ignores DISCON". CLOSE is what ends such a socket.
void testDisconWithoutAConnectionIsIgnored()
{
    for (const bool listening : {false, true}) {
        UthernetIICard card(3);
        card.chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
        card.chip().setAllowLoopback(true);
        const auto reg = [](uint8_t r) { return static_cast<uint16_t>(pom2::kW5100S0Base + r); };
        if (listening) {
            assert(listenOnFreePort(card, pom2::kW5100S0Base) != 0);
        } else {
            writeAt(card, reg(pom2::kW5100SnMr), 0x01);             // TCP
            writeWordAt(card, reg(pom2::kW5100SnPort0), freeLoopbackPort());
            writeAt(card, reg(pom2::kW5100SnCr), pom2::kW5100SnCrOpen);
        }
        const uint8_t state = listening ? pom2::kW5100SnSrListen : pom2::kW5100SnSrInit;
        assert(readAt(card, reg(pom2::kW5100SnSr)) == state);
        writeAt(card, reg(pom2::kW5100SnCr), pom2::kW5100SnCrDiscon);
        assert(readAt(card, reg(pom2::kW5100SnSr)) == state && "DISCON is ignored");
        assert((readAt(card, reg(pom2::kW5100SnIr)) & pom2::kW5100SnIrDiscon) == 0);
        writeAt(card, reg(pom2::kW5100SnCr), pom2::kW5100SnCrClose);
        assert(readAt(card, reg(pom2::kW5100SnSr)) == pom2::kW5100SnSrClosed);
    }
    std::printf("  DISCON without a connection is ignored\n");
}

int main()
{
    std::printf("Uthernet II / W5100 smoke test\n");
    testPowerOnDefaults();
    testIndirectWindowDecode();
    testDirectBusWithoutInd();
    testSoftResetPreservesAddress();
    testBufferCarve();
    testTcpSession();
    testMacRaw();
    testMacRawOnlyOnSocketZero();
    testIpRawUsesBroadcastMacForSubnetBroadcast();
    testIpRawAnswersArpForSipr();
    testIpRawTakesNoFragment();
    testRawSocketWithASmallRingRaisesRecv();
    testSnapshotRoundTrip();
    testHalfCloseWait();
    testSendAfterPeerResetSurvives();
    testRmsrShrinkUnderStagedData();
    testConnectGating();
    testMirrorWriteSymmetry();
    testSendOfExactlyTheWholeRing();
    testSendInSockInitKeepsTheRing();
    testSocketInterruptRegister();
    testGuestDisconRaisesTheDisconBit();
    testDisconWithoutAConnectionIsIgnored();
    testListenIsAnHonestFailure();
    testListenProbeIsBounded();
    testListenAcceptsLocalConnection();
    testListenSurvivesAFailedAccept();
    testListenRefusesConfiguredOwnPort();
    testFixedLocalPortReconnects();
    testCommonRegisterWritesStick();
    testSlotIrqFollowsIrAndImr();
    testSocketDestinationMacAndMssWritesStick();
    testRestoreClearsRingPointersAndKeepsTheDnsSetting();
    std::printf("PASS\n");
    return 0;
}
