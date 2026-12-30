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

// POM2 — W5100 host-socket seam.
//
// Pins that W5100Device drives its host socket through the W5100Socket
// interface, so device behaviour can be exercised with NO host socket opened:
// no bind, no connect, no port, nothing for a sandboxed or parallel CI run to
// collide with.
//
// The two cases below are the ones that were previously unreachable without a
// real peer on the far end, and both are behaviours the chip is expected to
// get right rather than incidental plumbing.

#include "SocketCompat.h"
#include "SocketUtil.h"
#include "W5100Device.h"
#include "W5100HostSockets.h"
#include "W5100Resolver.h"

#include "fakes/FakeW5100Socket.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

// The LISTEN case below counts LOG LINES, which means capturing stderr. POSIX
// only: on the platforms without dup2 the behavioural half of the case still
// runs and the count is simply not asserted.
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#define POM2_TEST_CAN_CAPTURE_STDERR 1
#include <unistd.h>
#else
#define POM2_TEST_CAN_CAPTURE_STDERR 0
#endif

namespace {

using namespace pom2;

constexpr uint16_t socketReg(int index, uint8_t offset)
{
    return static_cast<uint16_t>(kW5100S0Base + (index << 8) + offset);
}

// Drive the guest-visible register sequence for "open a TCP socket".
void openTcpSocket(W5100Device& device, int index)
{
    device.writeValueAt(socketReg(index, kW5100SnMr), kW5100SnMrTcp);
    device.writeValueAt(socketReg(index, kW5100SnCr), kW5100SnCrOpen);
}

void connectTo(W5100Device& device, int index, uint32_t ipBigEndian,
               uint16_t port)
{
    device.writeValueAt(socketReg(index, kW5100SnDipr0),
                        static_cast<uint8_t>(ipBigEndian >> 24));
    device.writeValueAt(socketReg(index, kW5100SnDipr0 + 1),
                        static_cast<uint8_t>(ipBigEndian >> 16));
    device.writeValueAt(socketReg(index, kW5100SnDipr0 + 2),
                        static_cast<uint8_t>(ipBigEndian >> 8));
    device.writeValueAt(socketReg(index, kW5100SnDipr0 + 3),
                        static_cast<uint8_t>(ipBigEndian));
    device.writeValueAt(socketReg(index, kW5100SnDport0),
                        static_cast<uint8_t>(port >> 8));
    device.writeValueAt(socketReg(index, kW5100SnDport1),
                        static_cast<uint8_t>(port));
    device.writeValueAt(socketReg(index, kW5100SnCr), kW5100SnCrConnect);
}

// W5100 §4.2, p. 36, and WIZnet w5100.h. Equal physical offsets
// can mean one full turn. Only RECV commits the guest's read pointer.
void testFullReceiveRing()
{
    for (unsigned bits = 0; bits < 4; ++bits)
    for (bool udp : {false, true}) {
        W5100Device device;
        auto factory = std::make_unique<test::FakeW5100SocketFactory>();
        auto* fake = factory.get();
        device.setSocketFactory(std::move(factory));
        device.reset(true);
        device.writeValueAt(kW5100Rmsr, bits);
        const unsigned capacity = 1024u << bits;
        const unsigned header = udp ? 8 : 0;
        auto put = [&](uint8_t reg, uint8_t value) { device.writeValueAt(socketReg(0, reg), value); };
        auto word = [&](uint8_t reg) {
            const unsigned hi = device.readValueAt(socketReg(0, reg));
            return hi * 256 + device.readValueAt(socketReg(0, reg + 1));
        };
        auto readPointer = [&](unsigned offset) {
            put(kW5100SnRxRd0, uint8_t(offset >> 8));
            put(kW5100SnRxRd1, uint8_t(offset));
        };
        put(kW5100SnMr, udp ? kW5100SnMrUdp : kW5100SnMrTcp);
        readPointer(0xBEEF);
        put(kW5100SnCr, kW5100SnCrOpen);
        assert(word(kW5100SnRxRd0) == 0);
        if (!udp) connectTo(device, 0, 0x0A000001u, 8080);
        auto feed = [&](unsigned n, uint8_t value) {
            test::FakeW5100HostSocket::Packet packet;
            packet.result = {W5100IoStatus::Ok, 0, 0, 0};
            packet.data.assign(n, value);
            fake->lastSocket->packets.push_back(std::move(packet));
            device.poll();
        };
        if (udp) {
            feed(capacity - header + 1, 0xFF);
            assert(word(kW5100SnRxRsr0) == 0);
        }
        // Cross the 16-bit boundary and return to the same ring position.
        for (unsigned base = 0; base <= 65536; base += capacity) {
            feed(capacity - header, 0xA5);
            assert(word(kW5100SnRxRsr0) == capacity);
            put(kW5100SnCr, kW5100SnCrRecv);
            assert(word(kW5100SnRxRsr0) == capacity);
            readPointer(base + capacity);
            assert(word(kW5100SnRxRsr0) == capacity);
            put(kW5100SnCr, kW5100SnCrRecv);
            assert(word(kW5100SnRxRsr0) == 0);
        }
        feed(capacity - header - 16, 0x11);
        feed(16 - header, 0x22);
        assert(word(kW5100SnRxRsr0) == capacity);
        assert(device.readValueAt(kW5100RxBase + capacity - 1) == 0x22);
        if (!udp) {
            // Same physical address both before and after the guest's
            // write, but persistent state must tell the two cases apart.
            for (unsigned advance : {0u, capacity}) {
                readPointer(capacity + advance);
                std::vector<uint8_t> saved;
                device.appendSessionState(saved);
                assert(saved[3] == 3);
                W5100Device restored;
                assert(restored.loadSessionState(saved.data(), saved.size()));
                restored.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrRecv);
                assert(restored.socketInfo(0).rxPending == capacity - advance);
                saved[3] = 1;
                assert(!restored.loadSessionState(saved.data(), saved.size()));
            }
        }
        readPointer(2 * capacity + 16);
        put(kW5100SnCr, kW5100SnCrRecv);
        assert(word(kW5100SnRxRsr0) == capacity - 16);
        feed(16 - header, 0x33);
        assert(word(kW5100SnRxRsr0) == capacity);
        assert(device.readValueAt(kW5100RxBase + 15) == 0x33);
        assert(device.readValueAt(kW5100RxBase + 16) == 0x11);
        // As little as a single TCP byte or only the UDP header fits.
        readPointer(2 * capacity + 16 + (udp ? 8 : 1));
        put(kW5100SnCr, kW5100SnCrRecv);
        feed(udp ? 0 : 1, 0x44);
        assert(word(kW5100SnRxRsr0) == capacity);
        if (udp) {
            assert(device.readValueAt(kW5100RxBase + 22) == 0);
            assert(device.readValueAt(kW5100RxBase + 23) == 0);
        } else {
            assert(device.readValueAt(kW5100RxBase + 16) == 0x44);
        }
        put(kW5100SnCr, kW5100SnCrClose);
        put(kW5100SnCr, kW5100SnCrOpen);
        assert(word(kW5100SnRxRd0) == 0 && word(kW5100SnRxRsr0) == 0);
    }
}

// ── Case 1: OPEN goes through the factory, and the kind follows SnMR ──────
void testOpenUsesInjectedFactory()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    auto* fake = factory.get();
    device.setSocketFactory(std::move(factory));
    device.reset(true);

    assert(fake->openCount == 0);
    assert(!device.socketInfo(0).hasHostSocket);

    openTcpSocket(device, 0);

    // One host socket, of the kind the guest asked for in SnMR. Nothing was
    // opened on the real stack: with the inline ::socket() call this test
    // could not have existed without binding something.
    assert(fake->openCount == 1);
    assert(fake->lastKind == W5100SocketKind::Tcp);
    assert(device.socketInfo(0).hasHostSocket);

    // CLOSE releases the handle, which is what closes the host socket now —
    // the owning handle replaced a raw fd plus a manual closeHostSocket().
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrClose);
    assert(!device.socketInfo(0).hasHostSocket);

    std::printf("  open routes through the factory, kind follows SnMR: OK\n");
}

// ── Case 2: a non-blocking connect parks in SYN_SENT until it completes ───
//
// This is the case the inline implementation could only reach against a real
// unreachable host, timing-dependent. The guest polls SN_SR for $13 (SYN_SENT)
// and must see $17 (ESTABLISHED) only once the connection actually completes.
void testConnectInProgressParksInSynSent()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    auto* fake = factory.get();
    fake->nextConnectResult = W5100ConnectResult::InProgress;
    fake->nextPollConnectResult = W5100ConnectResult::InProgress;
    device.setSocketFactory(std::move(factory));
    device.reset(true);

    openTcpSocket(device, 0);
    connectTo(device, 0, 0x0A000001u, 8080);

    assert(fake->lastSocket != nullptr);
    assert(fake->lastSocket->connectCount == 1);
    // The destination reached the socket as the guest wrote it.
    assert(fake->lastSocket->lastConnectPort != 0);
    assert(device.socketInfo(0).status == kW5100SnSrSynSent);

    // Still pending: poll() must not promote it.
    device.poll();
    assert(device.socketInfo(0).status == kW5100SnSrSynSent);

    // Completed: the next poll promotes to ESTABLISHED.
    fake->lastSocket->pollConnectResult = W5100ConnectResult::Connected;
    device.poll();
    assert(device.socketInfo(0).status == kW5100SnSrEstablished);

    std::printf("  connect InProgress parks in SYN_SENT, then promotes: OK\n");
}

// ── Case 3: a refused connection returns the socket to CLOSED ─────────────
void testConnectRefusedClosesSocket()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    auto* fake = factory.get();
    fake->nextConnectResult = W5100ConnectResult::InProgress;
    fake->nextPollConnectResult = W5100ConnectResult::Failed;
    device.setSocketFactory(std::move(factory));
    device.reset(true);

    openTcpSocket(device, 0);
    connectTo(device, 0, 0x0A000001u, 9);

    assert(device.socketInfo(0).status == kW5100SnSrSynSent);
    device.poll();
    // Refused / unreachable is CLOSED, which is what the guest polls SN_SR
    // for. Leaving it in SYN_SENT hangs every driver that waits on it.
    assert(device.socketInfo(0).status == kW5100SnSrClosed);
    assert(!device.socketInfo(0).hasHostSocket);

    std::printf("  refused connection returns to CLOSED: OK\n");
}

// ── Case 3b: a reset met while receiving closes the socket and says DISCON ─
void testResetWhileReceivingRaisesDiscon()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    auto* fake = factory.get();
    device.setSocketFactory(std::move(factory));
    device.reset(true);
    openTcpSocket(device, 0);
    connectTo(device, 0, 0x0A000001u, 8080);
    assert(device.socketInfo(0).status == kW5100SnSrEstablished);
    test::FakeW5100HostSocket::Packet reset;
    reset.result = {W5100IoStatus::Failed, 0, 0, 0};
    fake->lastSocket->packets.push_back(std::move(reset));
    device.poll();
    assert(device.socketInfo(0).status == kW5100SnSrClosed);
    assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrDiscon);
    std::printf("  a reset while receiving raises DISCON: OK\n");
}

// ── Case 4: a driver that MASKS Sn_TX_WR still sends exactly what it staged ─
//
// Sn_TX_RD/WR are free-running counters in the datasheet, but a driver that
// writes them back reduced to the ring (`wr = (wr + len) & (size - 1)`) is
// tolerated ([E]: no driver known). The first wrap then makes the unmasked difference
// meaningless — rd = $07C0, wr = $0064 differ by $F8A4 — and clamping that to
// the ring size sent the WHOLE 2 KB buffer: 164 staged bytes followed by 1884
// bytes of stale ring, after which Sn_TX_FSR read 0 and the guest stalled.
void testMaskedTxPointersSendOnlyTheStagedBytes()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    auto* fake = factory.get();
    device.setSocketFactory(std::move(factory));
    device.reset(true);

    openTcpSocket(device, 0);
    // 10.0.0.1 — RFC 1918, which the destination policy allows.
    connectTo(device, 0, 0x0A000001u, 8080);
    assert(device.socketInfo(0).status == kW5100SnSrEstablished);

    // Default TMSR ($55) gives socket 0 a 2 KB ring based at $4000. Sn_TX_RD
    // is read-only, as on the chip, so the read pointer is moved the only way
    // a guest can move it: by sending. 1984 bytes leaves rd == wr == $07C0.
    constexpr uint16_t kSize    = 2048;
    constexpr uint16_t kTxBase  = kW5100TxBase;
    constexpr uint16_t kReadPtr = 0x07C0;          // 1984
    constexpr uint16_t kStaged  = 164;             // wraps past the end

    auto setWritePtr = [&](uint16_t wr) {
        device.writeValueAt(socketReg(0, kW5100SnTxWr0),
                            static_cast<uint8_t>(wr >> 8));
        device.writeValueAt(socketReg(0, kW5100SnTxWr1),
                            static_cast<uint8_t>(wr));
    };

    for (uint16_t off = 0; off < kReadPtr; ++off)
        device.writeValueAt(static_cast<uint16_t>(kTxBase + off), 0x11);
    setWritePtr(kReadPtr);
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrSend);
    assert(fake->lastSocket != nullptr);
    assert(fake->lastSocket->sentBytes.size() == kReadPtr);
    fake->lastSocket->sentBytes.clear();

    // The guest now stages 164 bytes across the wrap and writes the pointer
    // back MASKED: (1984 + 164) & 2047 == $0064.
    for (uint16_t k = 0; k < kStaged; ++k) {
        const uint16_t offset = static_cast<uint16_t>((kReadPtr + k) & (kSize - 1));
        device.writeValueAt(static_cast<uint16_t>(kTxBase + offset),
                            static_cast<uint8_t>(0x40 + (k & 0x1F)));
    }
    // …and the rest of the ring holds something else entirely, so a send that
    // over-reads is visible rather than plausible.
    for (uint16_t off = 0; off < kSize; ++off) {
        const uint16_t staged =
            static_cast<uint16_t>((off - kReadPtr) & (kSize - 1));
        if (staged < kStaged) continue;
        device.writeValueAt(static_cast<uint16_t>(kTxBase + off), 0xEE);
    }
    setWritePtr(static_cast<uint16_t>((kReadPtr + kStaged) & (kSize - 1)));

    // Sn_TX_FSR must agree BEFORE the send, or the guest never writes at all.
    const uint16_t free =
        static_cast<uint16_t>((device.readValueAt(socketReg(0, kW5100SnTxFsr0)) << 8) |
                               device.readValueAt(socketReg(0, kW5100SnTxFsr1)));
    assert(free == kSize - kStaged);

    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrSend);

    assert(fake->lastSocket->sentBytes.size() == kStaged);
    for (uint16_t k = 0; k < kStaged; ++k)
        assert(fake->lastSocket->sentBytes[k] ==
               static_cast<uint8_t>(0x40 + (k & 0x1F)));

    std::printf("  masked TX pointers send exactly the staged bytes: OK\n");
}

// ── Case 5: the guest may not reach the host's own loopback services ───────
//
// TCP/UDP run on HOST sockets, so 127.0.0.1 was a CONNECT away — and POM2's AI
// control server sits there answering a loopback client with no Origin as if
// it were native. The chip's own failure for an unreachable destination is
// SOCK_CLOSED + TIMEOUT, which is what a driver is written to see.
void testLoopbackDestinationIsRefused()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    auto* fake = factory.get();
    device.setSocketFactory(std::move(factory));
    device.reset(true);

    openTcpSocket(device, 0);
    connectTo(device, 0, 0x7F000001u, 6503);      // 127.0.0.1, the AI server

    // NOT fake->lastSocket->connectCount: the refusal path closes the socket,
    // so that pointer dangles by the time we get here (ASan caught it on the
    // nightly). The factory's tally outlives every socket it made.
    assert(fake->connectAttempts == 0);           // never even attempted
    assert(device.socketInfo(0).status == kW5100SnSrClosed);
    assert(!device.socketInfo(0).hasHostSocket);
    assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrTimeout);

    // The same address with the escape hatch open connects normally: the
    // policy is a default, not a wall.
    device.setAllowLoopback(true);
    openTcpSocket(device, 0);
    connectTo(device, 0, 0x7F000001u, 6503);
    assert(device.socketInfo(0).status == kW5100SnSrEstablished);

    // …and 224/4, 169.254/16, 0/8 and the metadata service 100.100.100.200
    // ([B] Alibaba ECS docs, read 2026-12-22) and Azure's 168.63.129.16
    // (source: nat::routeDestination) are refused whatever that setting says.
    for (const uint32_t bad : { 0xE0000001u, 0xA9FE0001u, 0x00000001u,
                                0xFFFFFFFFu, 0x646464C8u, 0xA83F8110u }) {
        openTcpSocket(device, 0);
        connectTo(device, 0, bad, 80);
        assert(device.socketInfo(0).status == kW5100SnSrClosed);
    }

    std::printf("  loopback / link-local / multicast destinations refused: OK\n");
}

// The UDP path is the OTHER half of the same escape: a datagram needs no
// CONNECT to reach 127.0.0.1:6503.
// DISCON is graceful: the FIN follows the data SEND_OK already reported.
// With a tail still owed to a slow peer, the socket waits in FIN_WAIT until
// poll() has flushed it, then closes; it used to drop the tail at once.
void testDisconFlushesThePendingTail()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    auto* fake = factory.get();
    device.setSocketFactory(std::move(factory));
    device.reset(true);
    openTcpSocket(device, 0);
    connectTo(device, 0, 0x0A000001u, 8080);
    assert(device.socketInfo(0).status == kW5100SnSrEstablished);
    auto* sock = fake->lastSocket;
    sock->sendResult = {W5100IoStatus::WouldBlock, 0};   // peer not reading
    for (uint16_t k = 0; k < 100; ++k)
        device.writeValueAt(static_cast<uint16_t>(kW5100TxBase + k), static_cast<uint8_t>(k));
    device.writeValueAt(socketReg(0, kW5100SnTxWr0), 0x00);
    device.writeValueAt(socketReg(0, kW5100SnTxWr1), 100);
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrSend);
    assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrSendOk);
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrDiscon);
    assert(device.socketInfo(0).status == kW5100SnSrFinWait && "the FIN waits for the data");
    const uint64_t before = device.bytesSent();
    const int attempts = fake->sendAttempts;
    sock->sendResult = {W5100IoStatus::Ok, 0};             // the peer drains
    device.poll();
    // (`sock` is gone now: the close released the host socket.)
    assert(fake->sendAttempts == attempts + 1 && device.bytesSent() - before == 100 &&
           "the tail reached the peer");
    assert(device.socketInfo(0).status == kW5100SnSrClosed);
    // [B] W5100 datasheet v1.1.6 § 5.2.1.1 "First method": the driver waits
    // on Sn_IR DISCON after its DISCON. The deferred close raised nothing.
    assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrDiscon &&
           "the deferred close raises DISCON like the immediate one");
    assert(fake->finishes == 1 && "the deferred close sends a FIN");
    openTcpSocket(device, 0);
    connectTo(device, 0, 0x0A000001u, 8080);
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrDiscon);
    assert(fake->finishes == 2 && "so does the immediate one");
    std::printf("  DISCON sends the pending tail before closing: OK\n");
}

// NET-1 (bug hunt 2026-11-01 round 2): the same from CLOSE_WAIT. The peer
// half-closed; the guest SENDs its answer (HTTP/1.0, IRC), the host takes
// part of it, SEND_OK is raised, and DISCON used to take the `else` arm and
// drop the tail with the fd. Now the socket waits in LAST_ACK for the drain.
void testDisconFromCloseWaitFlushesThePendingTail()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    auto* fake = factory.get();
    device.setSocketFactory(std::move(factory));
    device.reset(true);
    openTcpSocket(device, 0);
    connectTo(device, 0, 0x0A000001u, 8080);
    assert(device.socketInfo(0).status == kW5100SnSrEstablished);
    auto* sock = fake->lastSocket;
    test::FakeW5100HostSocket::Packet fin;
    fin.result = {W5100IoStatus::Ok, 0, 0, 0};           // the peer's FIN
    sock->packets.push_back(fin);
    device.poll();
    assert(device.socketInfo(0).status == kW5100SnSrCloseWait);
    device.writeValueAt(socketReg(0, kW5100SnIr), kW5100SnIrDiscon);   // ack it
    assert(!(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrDiscon));

    sock->sendResult = {W5100IoStatus::WouldBlock, 0};   // peer not reading
    for (uint16_t k = 0; k < 100; ++k)
        device.writeValueAt(static_cast<uint16_t>(kW5100TxBase + k), static_cast<uint8_t>(k));
    device.writeValueAt(socketReg(0, kW5100SnTxWr0), 0x00);
    device.writeValueAt(socketReg(0, kW5100SnTxWr1), 100);
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrSend);
    assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrSendOk);
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrDiscon);
    if (device.socketInfo(0).status != kW5100SnSrLastAck) {
        std::printf("FAIL: DISCON from CLOSE_WAIT with a tail owed did not "
                    "wait in LAST_ACK (Sn_SR=$%02X)\n", device.socketInfo(0).status);
        std::exit(1);
    }
    const uint64_t before = device.bytesSent();
    sock->sendResult = {W5100IoStatus::Ok, 0};             // the peer drains
    device.poll();
    assert(device.bytesSent() - before == 100 && "the tail reached the peer");
    assert(device.socketInfo(0).status == kW5100SnSrClosed);
    assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrDiscon);
    std::printf("  DISCON from CLOSE_WAIT sends the pending tail first: OK\n");
}

// NET-4: LISTEN outside SOCK_INIT is not a LISTEN. It fell into the
// refusal path and tore down a live ESTABLISHED connection, raising TIMEOUT.
void testListenOnALiveSocketIsIgnored()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    device.setSocketFactory(std::move(factory));
    device.reset(true);
    openTcpSocket(device, 0);
    connectTo(device, 0, 0x0A000001u, 8080);
    assert(device.socketInfo(0).status == kW5100SnSrEstablished);
    device.writeValueAt(socketReg(0, kW5100SnIr), 0xFF);   // ack everything
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrListen);
    if (device.socketInfo(0).status != kW5100SnSrEstablished ||
        (device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrTimeout)) {
        std::printf("FAIL: LISTEN on an ESTABLISHED socket tore it down\n");
        std::exit(1);
    }
    std::printf("  LISTEN on a live socket is ignored: OK\n");
}

// A DISCON waiting on its tail whose connection dies instead: the
// termination failed, and the datasheet answers that with TIMEOUT.
void testDisconTailFailureRaisesTimeout()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    auto* fake = factory.get();
    device.setSocketFactory(std::move(factory));
    device.reset(true);
    openTcpSocket(device, 0);
    connectTo(device, 0, 0x0A000001u, 8080);
    auto* sock = fake->lastSocket;
    sock->sendResult = {W5100IoStatus::WouldBlock, 0};
    device.writeValueAt(socketReg(0, kW5100SnTxWr0), 0x00);
    device.writeValueAt(socketReg(0, kW5100SnTxWr1), 10);
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrSend);
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrDiscon);
    assert(device.socketInfo(0).status == kW5100SnSrFinWait);
    sock->sendResult = {W5100IoStatus::Failed, 0};         // reset by peer
    device.poll();
    assert(device.socketInfo(0).status == kW5100SnSrClosed);
    assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrTimeout);
    std::printf("  a DISCON whose tail cannot be sent ends in TIMEOUT: OK\n");
}

// The same with no DISCON: a TCP send that fails, at once or from the kept
// tail, closes the socket and says TIMEOUT ([B] data sheet v1.2.8 p. 29).
// Until 2026-12-23 Sn_IR read 0 there, and ioLibrary's send() looks at it.
void testFailedTcpSendRaisesTimeout()
{
    for (const bool fromTail : {false, true}) {
        W5100Device device;
        auto factory = std::make_unique<test::FakeW5100SocketFactory>();
        auto* fake = factory.get();
        device.setSocketFactory(std::move(factory));
        device.reset(true);
        openTcpSocket(device, 0);
        connectTo(device, 0, 0x0A000001u, 8080);
        assert(device.socketInfo(0).status == kW5100SnSrEstablished);
        device.writeValueAt(socketReg(0, kW5100SnIr), 0xFF);   // ack CON
        auto* sock = fake->lastSocket;
        sock->sendResult = {fromTail ? W5100IoStatus::WouldBlock : W5100IoStatus::Failed, 0};
        device.writeValueAt(socketReg(0, kW5100SnTxWr0), 0x00);
        device.writeValueAt(socketReg(0, kW5100SnTxWr1), 10);
        device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrSend);
        if (fromTail) {
            assert(device.socketInfo(0).status == kW5100SnSrEstablished);
            device.writeValueAt(socketReg(0, kW5100SnIr), 0xFF);   // ack SEND_OK
            sock->sendResult = {W5100IoStatus::Failed, 0};
            device.poll();
        }
        assert(device.socketInfo(0).status == kW5100SnSrClosed);
        const uint8_t ir = device.readValueAt(socketReg(0, kW5100SnIr));
        assert((ir & kW5100SnIrTimeout) && !(ir & kW5100SnIrSendOk));
        (void)ir;
    }
    std::printf("  a TCP send that fails ends in TIMEOUT: OK\n");
}

// The third way there: a peer that takes nothing. The tail grows with each
// SEND, and past 1 MiB the socket closes with TIMEOUT, not SEND_OK.
void testStalledPeerRaisesTimeout()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    auto* fake = factory.get();
    device.setSocketFactory(std::move(factory));
    device.reset(true);
    openTcpSocket(device, 0);
    connectTo(device, 0, 0x0A000001u, 8080);
    fake->lastSocket->sendResult = {W5100IoStatus::WouldBlock, 0};
    constexpr uint32_t kChunk = 2048, kFull = (1u << 20) / kChunk;   // the ring, whole
    for (uint32_t n = 1; n <= kFull + 1; ++n) {
        assert(device.socketInfo(0).status == kW5100SnSrEstablished);
        device.writeValueAt(socketReg(0, kW5100SnIr), 0xFF);
        device.writeValueAt(socketReg(0, kW5100SnTxWr0), static_cast<uint8_t>((n * kChunk) >> 8));
        device.writeValueAt(socketReg(0, kW5100SnTxWr1), 0x00);
        device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrSend);
    }
    assert(device.socketInfo(0).status == kW5100SnSrClosed);
    const uint8_t ir = device.readValueAt(socketReg(0, kW5100SnIr));
    assert((ir & kW5100SnIrTimeout) && !(ir & kW5100SnIrSendOk));
    (void)ir;
    std::printf("  a peer that takes nothing ends in TIMEOUT past 1 MiB: OK\n");
}

// The chip receives on its own: a peer's FIN moves Sn_SR to CLOSE_WAIT and
// raises DISCON with the guest never reading Sn_RX_RSR, and data raises
// RECV. A driver waiting on Sn_SR or Sn_IR used to wait for ever.
void testReceiveWithoutReadingRsr()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    auto* fake = factory.get();
    device.setSocketFactory(std::move(factory));
    device.reset(true);
    openTcpSocket(device, 0);
    connectTo(device, 0, 0x0A000001u, 8080);
    assert(device.socketInfo(0).status == kW5100SnSrEstablished);
    test::FakeW5100HostSocket::Packet data;
    data.result = {W5100IoStatus::Ok, 0, 0, 0};
    data.data = {'h', 'i'};
    fake->lastSocket->packets.push_back(data);
    device.poll();
    assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrRecv);
    assert(device.socketInfo(0).rxPending == 2);
    test::FakeW5100HostSocket::Packet fin;
    fin.result = {W5100IoStatus::Ok, 0, 0, 0};          // 0 bytes: orderly close
    fake->lastSocket->packets.push_back(fin);
    device.poll();
    assert(device.socketInfo(0).status == kW5100SnSrCloseWait);
    assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrDiscon);
    std::printf("  data and the peer's FIN arrive without an RSR read: OK\n");
}

void testLoopbackDatagramIsRefused()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    auto* fake = factory.get();
    device.setSocketFactory(std::move(factory));
    device.reset(true);

    device.writeValueAt(socketReg(0, kW5100SnMr), kW5100SnMrUdp);
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrOpen);
    assert(device.socketInfo(0).status == kW5100SnSrUdp);

    // Destination 127.0.0.1:6503, one byte staged, SEND.
    for (int b = 0; b < 4; ++b)
        device.writeValueAt(socketReg(0, static_cast<uint8_t>(kW5100SnDipr0 + b)),
                            b == 0 ? 0x7F : (b == 3 ? 0x01 : 0x00));
    device.writeValueAt(socketReg(0, kW5100SnDport0), 0x19);
    device.writeValueAt(socketReg(0, kW5100SnDport1), 0x67);   // 6503
    device.writeValueAt(kW5100TxBase, 0x2F);
    device.writeValueAt(socketReg(0, kW5100SnTxWr0), 0x00);
    device.writeValueAt(socketReg(0, kW5100SnTxWr1), 0x01);
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrSend);

    assert(fake->sendAttempts == 0 &&
           "a loopback datagram must never reach a host socket");
    // ONE datagram, not the socket (the chip's answer to an undeliverable
    // datagram): TIMEOUT, no SEND_OK, and Sn_SR still SOCK_UDP — closing it
    // made the next SEND a no-op that an ioLibrary sendto() waited on for ever.
    assert(device.socketInfo(0).status == kW5100SnSrUdp);
    const uint8_t ir = device.readValueAt(socketReg(0, kW5100SnIr));
    assert((ir & kW5100SnIrTimeout) && !(ir & kW5100SnIrSendOk));

    // A datagram to the metadata service 100.100.100.200 is refused the
    // same way, with the loopback opt-in on.
    device.setAllowLoopback(true);
    device.writeValueAt(socketReg(0, kW5100SnIr), 0xFF);       // clear
    for (int b = 0; b < 4; ++b)
        device.writeValueAt(socketReg(0, static_cast<uint8_t>(kW5100SnDipr0 + b)),
                            b == 3 ? 200 : 100);
    device.writeValueAt(socketReg(0, kW5100SnTxWr1), 0x02);
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrSend);
    assert(fake->sendAttempts == 0 &&
           "a datagram to a metadata service must never reach a host socket");
    assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrTimeout);

    std::printf("  loopback datagram refused, the socket kept: OK\n");
}

// ── Case 5a: a UDP SEND above 1472 bytes goes out in datagrams of 1472 ────
void testLargeUdpSendIsCut()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    auto* fake = factory.get();
    device.setSocketFactory(std::move(factory));
    device.reset(true);
    device.writeValueAt(kW5100Tmsr, 0x02);                      // socket 0: 4 KB
    device.writeValueAt(socketReg(0, kW5100SnMr), kW5100SnMrUdp);
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrOpen);
    const uint8_t to[] = { 10, 0, 0, 1, 0x1F, 0x90 };
    for (int i = 0; i < 4; ++i) device.writeValueAt(socketReg(0, uint8_t(kW5100SnDipr0 + i)), to[i]);
    device.writeValueAt(socketReg(0, kW5100SnDport0), to[4]);
    device.writeValueAt(socketReg(0, kW5100SnDport1), to[5]);
    device.writeValueAt(socketReg(0, kW5100SnTxWr0), 3000 >> 8);
    device.writeValueAt(socketReg(0, kW5100SnTxWr1), 3000 & 255);
    const int before = fake->sendAttempts;
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrSend);
    assert(fake->sendAttempts - before == 3);                    // 1472, 1472, 56
    assert(fake->lastSocket->sentBytes.size() == 3000);
    assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrSendOk);
    std::printf("  a UDP SEND of 3000 bytes is three datagrams: OK\n");
}

// ── Case 5b: a discarded datagram is one datagram, not the socket ─────────
//
// Bug hunt #8. sendto() reports ENETUNREACH / EHOSTUNREACH (host off the
// network) through the same channel as a genuine fault; only the fault may
// close the socket, or a UDP client that loops SEND/RECV goes silent for good.
// [B] W5100 data sheet v1.2.8 p. 55 (page image): "Timeout occurs if remote
// peer does not exist or data transmission is not normally processed" — so
// TIMEOUT, no SEND_OK. ECONNREFUSED is the ICMP answer to an EARLIER datagram:
// SEND_OK stands for this one.
void testDiscardedDatagramKeepsTheSocket()
{
    for (const W5100IoStatus outcome : { W5100IoStatus::Discarded,
                                         W5100IoStatus::EarlierRefused,
                                         W5100IoStatus::Failed }) {
        const bool genuine = outcome == W5100IoStatus::Failed;
        W5100Device device;
        auto factory = std::make_unique<test::FakeW5100SocketFactory>();
        auto* fake = factory.get();
        device.setSocketFactory(std::move(factory));
        device.reset(true);

        device.writeValueAt(socketReg(0, kW5100SnMr), kW5100SnMrUdp);
        device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrOpen);
        assert(device.socketInfo(0).status == kW5100SnSrUdp);
        fake->lastSocket->sendResult =
            W5100SendResult{outcome, 0};

        // Destination 10.0.2.2:123, one byte staged, SEND.
        const uint8_t ip[4] = { 10, 0, 2, 2 };
        for (int b = 0; b < 4; ++b)
            device.writeValueAt(socketReg(0, static_cast<uint8_t>(kW5100SnDipr0 + b)), ip[b]);
        device.writeValueAt(socketReg(0, kW5100SnDport0), 0x00);
        device.writeValueAt(socketReg(0, kW5100SnDport1), 0x7B);
        device.writeValueAt(kW5100TxBase, 0x2F);
        device.writeValueAt(socketReg(0, kW5100SnTxWr0), 0x00);
        device.writeValueAt(socketReg(0, kW5100SnTxWr1), 0x01);
        device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrSend);

        if (genuine) {
            assert(device.socketInfo(0).status == kW5100SnSrClosed &&
                   "a genuine socket fault must still close the socket");
            // …and say so: ioLibrary's sendto() polls Sn_IR for SEND_OK or
            // TIMEOUT only, and the close had zeroed it (bug hunt 2026-10-23).
            assert((device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrTimeout) &&
                   "a UDP send fault left sendto() nothing to end its wait");
        } else {
            assert(device.socketInfo(0).status == kW5100SnSrUdp &&
                   "one undeliverable datagram destroyed the guest's UDP socket");
            assert(device.socketInfo(0).hasHostSocket);
            const uint8_t ir = device.readValueAt(socketReg(0, kW5100SnIr));
            assert(ir == (outcome == W5100IoStatus::Discarded ? kW5100SnIrTimeout
                                                              : kW5100SnIrSendOk) &&
                   "TIMEOUT for a datagram that did not leave, SEND_OK otherwise");
        }
    }
    // The host half: which errno is which.
#ifdef _WIN32
    assert(errDatagramEarlierRefused(WSAECONNRESET) && !errDatagramEarlierRefused(WSAEHOSTUNREACH));
#else
    assert(errDatagramEarlierRefused(ECONNREFUSED) && !errDatagramEarlierRefused(EHOSTUNREACH));
#endif
    std::printf("  discarded datagram keeps the socket, a fault closes it: OK\n");
}

// ── Case 6: the guest may not claim any local port it likes ───────────────
//
// Sn_PORT is claimed on the HOST, on every interface. A privileged port would
// shadow a real service; POM2's own listeners would let the guest stand in
// front of the AI server, the SSC's telnet bridge or the FujiNet relay. Both
// refusals fall back to an ephemeral port, which is every request/response
// exchange an Apple II program actually attempts.
void testLocalPortPolicy()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    auto* fake = factory.get();
    device.setSocketFactory(std::move(factory));
    device.reset(true);

    auto openUdpOnPort = [&](uint16_t port) {
        device.writeValueAt(socketReg(0, kW5100SnPort0),
                            static_cast<uint8_t>(port >> 8));
        device.writeValueAt(socketReg(0, kW5100SnPort1),
                            static_cast<uint8_t>(port));
        device.writeValueAt(socketReg(0, kW5100SnMr), kW5100SnMrUdp);
        device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrOpen);
    };

    // 68 (DHCP client) is exactly what Sn_PORT exists for on real silicon —
    // but claiming it on the host means shadowing the host's own DHCP client.
    openUdpOnPort(68);
    assert(fake->lastSocket->bindCount == 0);
    assert(device.socketInfo(0).status == kW5100SnSrUdp);   // still usable

    openUdpOnPort(6503);                                    // the AI server
    assert(fake->lastSocket->bindCount == 0);

    // An ordinary high port is claimed as the datasheet says.
    openUdpOnPort(14000);
    assert(fake->lastSocket->bindCount == 1);
    assert(fake->lastSocket->lastBindPort == 14000);

    std::printf("  local-port policy refuses privileged + POM2 ports: OK\n");
}

#if POM2_TEST_CAN_CAPTURE_STDERR
/// Run `fn` with stderr redirected into a pipe and return what it wrote.
/// The pipe buffer is far larger than the handful of lines expected here.
std::string captureStderr(void (*fn)(W5100Device&), W5100Device& device)
{
    int pipeFds[2] = { -1, -1 };
    if (pipe(pipeFds) != 0) return {};
    std::fflush(stderr);
    const int saved = dup(STDERR_FILENO);
    dup2(pipeFds[1], STDERR_FILENO);
    close(pipeFds[1]);

    fn(device);

    std::fflush(stderr);
    dup2(saved, STDERR_FILENO);
    close(saved);

    std::string out;
    char buf[4096];
    ssize_t got = 0;
    while ((got = read(pipeFds[0], buf, sizeof buf)) > 0)
        out.append(buf, static_cast<std::size_t>(got));
    close(pipeFds[0]);
    return out;
}
#endif

void listenLoop(W5100Device& device)
{
    // The canonical W5100 server loop, retried the way a driver retries it.
    for (int i = 0; i < 16; ++i) {
        openTcpSocket(device, 0);
        device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrListen);
    }
}

// ── Case 7: LISTEN's refusal is said ONCE, not once per lap ───────────────
//
// LISTEN cannot be honoured (there is no inbound path), and the honest answer
// is the chip's own SOCK_CLOSED + TIMEOUT — which makes the driver's server
// loop go round again. Every lap used to cost an unbuffered stderr write on
// the CPU thread with the emulator's state mutex held.
void testListenWarnsOncePerSocket()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    device.setSocketFactory(std::move(factory));
    device.reset(true);

#if POM2_TEST_CAN_CAPTURE_STDERR
    const std::string logged = captureStderr(&listenLoop, device);
    std::size_t lines = 0;
    for (std::size_t at = logged.find("LISTEN is not supported");
         at != std::string::npos;
         at = logged.find("LISTEN is not supported", at + 1))
        ++lines;
    assert(lines == 1);
#else
    listenLoop(device);
#endif

    // The ANSWER is unchanged — every lap still ends CLOSED with TIMEOUT set,
    // which is what the driver polls.
    assert(device.socketInfo(0).status == kW5100SnSrClosed);
    assert(!device.socketInfo(0).hasHostSocket);
    assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrTimeout);

    // A power cycle re-arms the warning: a fresh session deserves the reason.
    device.reset(true);
    openTcpSocket(device, 0);
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrListen);
    assert(device.socketInfo(0).status == kW5100SnSrClosed);

    std::printf("  LISTEN refusal logged once per socket: OK\n");
}

void testListenAcceptAndPolicy()
{
    W5100Device device;
    auto factory = std::make_unique<test::FakeW5100SocketFactory>();
    auto* fake = factory.get();
    device.setSocketFactory(std::move(factory));
    device.reset(true);
    device.writeValueAt(socketReg(0, kW5100SnPort0), 0x20);
    device.writeValueAt(socketReg(0, kW5100SnPort1), 0x00);
    openTcpSocket(device, 0);
    fake->lastSocket->listenResult = true;
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrListen);
    assert(device.socketInfo(0).status == kW5100SnSrClosed); // opt-in required
    device.setAllowLoopback(true);
    openTcpSocket(device, 0);
    auto* host = fake->lastSocket;
    host->listenResult = true;
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrListen);
    assert(device.socketInfo(0).status == kW5100SnSrListen);
    assert(host->listenCount == 1 && host->lastBindPort == 8192);
    device.poll();
    assert(device.socketInfo(0).status == kW5100SnSrListen);
    const uint8_t ip[4] = {127, 0, 0, 1}, port[2] = {0xAB, 0xCD};
    std::memcpy(&host->acceptAddress, ip, sizeof(ip));
    std::memcpy(&host->acceptPort, port, sizeof(port));
    host->acceptResult = W5100ConnectResult::Connected;
    device.poll();
    assert(device.socketInfo(0).status == kW5100SnSrEstablished);
    assert(device.socketInfo(0).remotePort == 0xABCD);
    for (int n = 0; n < 4; ++n)
        assert(device.readValueAt(socketReg(0, kW5100SnDipr0 + n)) == ip[n]);
    assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrCon);
    // All prohibited host ports remain prohibited for TCP servers too.
    for (const uint16_t forbidden : {uint16_t{0}, uint16_t{80}, uint16_t{1985}, uint16_t{6502}, uint16_t{6503}}) {
        device.writeValueAt(socketReg(0, kW5100SnPort0), forbidden >> 8);
        device.writeValueAt(socketReg(0, kW5100SnPort1), forbidden & 0xFF);
        openTcpSocket(device, 0);
        fake->lastSocket->listenResult = true;
        device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrListen);
        assert(device.socketInfo(0).status == kW5100SnSrClosed);
        assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrTimeout);
    }
    // An accept failure closes the listener and reaches guest timeout handling.
    device.writeValueAt(socketReg(0, kW5100SnPort0), 0x20);
    device.writeValueAt(socketReg(0, kW5100SnPort1), 0);
    openTcpSocket(device, 0);
    fake->lastSocket->listenResult = true;
    fake->lastSocket->acceptResult = W5100ConnectResult::Failed;
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrListen);
    device.poll();
    assert(device.socketInfo(0).status == kW5100SnSrClosed);
    assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrTimeout);
    openTcpSocket(device, 0);
    fake->lastSocket->listenResult = true;
    device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrListen);
    assert(device.socketInfo(0).status == kW5100SnSrListen);
    device.setAllowLoopback(false);
    device.poll();
    assert(device.socketInfo(0).status == kW5100SnSrClosed);
    assert(!device.socketInfo(0).hasHostSocket);
}

// ── Case 8: raw guest bytes never reach the host resolver ─────────────────
//
// The virtual-DNS name lives at socket offset $2A-$FF and is whatever the
// guest wrote there. It used to go straight to getaddrinfo() — every lookup is
// a query the host resolver puts on the wire, so an arbitrary name is an
// exfiltration channel — and, on failure, straight into a log line a human
// reads in a terminal, control bytes and all.
class RecordingResolver final : public W5100Resolver
{
public:
    Result resolve(const std::string& name, int) override
    {
        seen.push_back(name);
        Result r;
        r.status  = Status::Resolved;
        r.address = 0x0100000Au;      // 10.0.0.1, network byte order
        return r;
    }
    void poll() override {}
    void clearCache() override {}

    std::vector<std::string> seen;
};

void testVirtualDnsNamesAreValidated()
{
    W5100Device device;
    device.setSocketFactory(std::make_unique<test::FakeW5100SocketFactory>());
    auto resolver = std::make_unique<RecordingResolver>();
    auto* rec = resolver.get();
    device.setNameResolver(std::move(resolver));
    device.reset(true);

    auto openWithName = [&](const std::string& name) {
        device.writeValueAt(socketReg(0, kW5100SnDnsNameLen),
                            static_cast<uint8_t>(name.size()));
        for (std::size_t k = 0; k < name.size(); ++k)
            device.writeValueAt(
                socketReg(0, static_cast<uint8_t>(kW5100SnDnsNameBegin + k)),
                static_cast<uint8_t>(name[k]));
        device.writeValueAt(socketReg(0, kW5100SnMr),
                            kW5100SnMrTcp | kW5100SnVirtualDns);
        device.writeValueAt(socketReg(0, kW5100SnCr), kW5100SnCrOpen);
    };

    // An ordinary hostname goes through, and its answer lands in DIPR.
    openWithName("irc.libera.chat");
    assert(rec->seen.size() == 1 && rec->seen[0] == "irc.libera.chat");
    assert(device.readValueAt(socketReg(0, kW5100SnDipr0)) == 0x0A);

    // These do not: a control byte, a space, a label past 63 octets, an empty
    // label. None of them can be a name that would have resolved, so refusing
    // them costs the guest nothing.
    const std::string tooLongLabel(64, 'a');
    for (const std::string& bad : { std::string("a\x07\x1b[2Jb.test"),
                                    std::string("has space.test"),
                                    tooLongLabel + ".test",
                                    std::string(".leading.test"),
                                    std::string("double..dot.test"),
                                    std::string("under_score.test") }) {
        openWithName(bad);
        // Nothing new reached the resolver…
        assert(rec->seen.size() == 1);
        // …and DIPR is left at the extension's "resolution failed" marker.
        assert(device.readValueAt(socketReg(0, kW5100SnDipr0)) == 0x00);
    }

    std::printf("  virtual-DNS names are validated before the lookup: OK\n");
}

// ── Case 9: a refusal loop is logged once per cause, not once per lap ─────
//
// CONNECT to a fenced address, SEND a datagram to one, OPEN over a name that
// is not a hostname: each is refused on the CPU thread under stateMutex, and
// a guest that retries in a loop used to write one log line per lap — tens of
// thousands a second. The ANSWER is unchanged on every lap; only the line is
// said once per operation and reason, a power cycle re-arms it, and the
// guest's own MR RST does not.
void refusalLoop(W5100Device& device)
{
    for (int lap = 0; lap < 16; ++lap) {
        openTcpSocket(device, 0);
        connectTo(device, 0, 0x7F000001u, 6503);          // 127.0.0.1
        assert(device.socketInfo(0).status == kW5100SnSrClosed);
        assert(device.readValueAt(socketReg(0, kW5100SnIr)) & kW5100SnIrTimeout);
    }

    device.writeValueAt(socketReg(1, kW5100SnMr), kW5100SnMrUdp);
    device.writeValueAt(socketReg(1, kW5100SnCr), kW5100SnCrOpen);
    for (int b = 0; b < 4; ++b)                           // 169.254.0.1:6503
        device.writeValueAt(socketReg(1, static_cast<uint8_t>(kW5100SnDipr0 + b)),
                            b == 0 ? 0xA9 : (b == 1 ? 0xFE : (b == 3 ? 0x01 : 0x00)));
    device.writeValueAt(socketReg(1, kW5100SnDport0), 0x19);
    device.writeValueAt(socketReg(1, kW5100SnDport1), 0x67);
    for (int lap = 0; lap < 16; ++lap) {
        // One more staged byte per lap, so every SEND has a datagram to refuse.
        device.writeValueAt(socketReg(1, kW5100SnTxWr0), 0x00);
        device.writeValueAt(socketReg(1, kW5100SnTxWr1), static_cast<uint8_t>(lap + 1));
        device.writeValueAt(socketReg(1, kW5100SnCr), kW5100SnCrSend);
        assert(device.socketInfo(1).status == kW5100SnSrUdp);
    }

    const std::string bad = "has space.test";
    for (int lap = 0; lap < 16; ++lap) {
        device.writeValueAt(socketReg(2, kW5100SnDnsNameLen),
                            static_cast<uint8_t>(bad.size()));
        for (std::size_t k = 0; k < bad.size(); ++k)
            device.writeValueAt(
                socketReg(2, static_cast<uint8_t>(kW5100SnDnsNameBegin + k)),
                static_cast<uint8_t>(bad[k]));
        device.writeValueAt(socketReg(2, kW5100SnMr),
                            kW5100SnMrTcp | kW5100SnVirtualDns);
        device.writeValueAt(socketReg(2, kW5100SnCr), kW5100SnCrOpen);
        assert(device.readValueAt(socketReg(2, kW5100SnDipr0)) == 0x00);
    }
}

#if POM2_TEST_CAN_CAPTURE_STDERR
std::size_t countLines(const std::string& logged, const char* needle)
{
    std::size_t lines = 0;
    for (std::size_t at = logged.find(needle); at != std::string::npos;
         at = logged.find(needle, at + 1))
        ++lines;
    return lines;
}
#endif

void testRefusalsWarnOncePerCause()
{
    W5100Device device;
    device.setSocketFactory(std::make_unique<test::FakeW5100SocketFactory>());
    device.setNameResolver(std::make_unique<RecordingResolver>());
    device.reset(true);

#if POM2_TEST_CAN_CAPTURE_STDERR
    const std::string logged = captureStderr(&refusalLoop, device);
    assert(countLines(logged, ": CONNECT to ") == 1);
    assert(countLines(logged, ": datagram to ") == 1);
    assert(countLines(logged, "virtual-DNS name rejected") == 1);

    // A different reason is its own line: 0.0.0.0 (the "DNS failed" marker)
    // is said even though the 127.0.0.1 refusal already was, and the other
    // way round below — the first refusal must not hide the loopback one.
    const std::string unset = captureStderr(
        [](W5100Device& d) {
            for (int lap = 0; lap < 4; ++lap) {
                openTcpSocket(d, 0);
                connectTo(d, 0, 0x00000000u, 80);
            }
        },
        device);
    assert(countLines(unset, ": CONNECT to 0.0.0.0 ") == 1);

    // The guest's own MR RST, written by every driver at initialisation,
    // does NOT re-arm them: a program re-initialising the card after each
    // refusal would otherwise bring the flood straight back.
    const std::string softLap = captureStderr(
        [](W5100Device& d) {
            for (int lap = 0; lap < 4; ++lap) {
                d.writeValueAt(kW5100Mr, kW5100MrRst);
                refusalLoop(d);
                listenLoop(d);
            }
        },
        device);
    assert(countLines(softLap, ": CONNECT to ") == 0);
    assert(countLines(softLap, ": datagram to ") == 0);
    assert(countLines(softLap, "virtual-DNS name rejected") == 0);
    assert(countLines(softLap, "LISTEN is not supported") == 1);

    // A power cycle or Ctrl-Reset re-arms them: a fresh session deserves
    // the reasons.
    device.reset(true);
    const std::string again = captureStderr(&refusalLoop, device);
    assert(countLines(again, ": CONNECT to ") == 1);

    // Loopback first this time, then 0.0.0.0: still two lines.
    const std::string both = captureStderr(
        [](W5100Device& d) {
            openTcpSocket(d, 0);
            connectTo(d, 0, 0x00000000u, 80);
        },
        device);
    assert(countLines(both, ": CONNECT to 0.0.0.0 ") == 1);

    // Three per-OPEN lines bypassed the rule until 2026-12-22: no resolver
    // (a restricted card), virtual DNS switched off, and the WASM build's
    // "no sockets" (not compiled here). A guest retrying OPEN flooded them.
    W5100Device bare;
    bare.setSocketFactory(std::make_unique<test::FakeW5100SocketFactory>());
    bare.reset(true);
    const auto dnsOpenLoop = [](W5100Device& d) {
        const std::string name = "irc.libera.chat";
        for (int lap = 0; lap < 16; ++lap) {
            d.writeValueAt(socketReg(2, kW5100SnDnsNameLen), static_cast<uint8_t>(name.size()));
            for (std::size_t k = 0; k < name.size(); ++k)
                d.writeValueAt(socketReg(2, static_cast<uint8_t>(kW5100SnDnsNameBegin + k)),
                               static_cast<uint8_t>(name[k]));
            d.writeValueAt(socketReg(2, kW5100SnMr), kW5100SnMrTcp | kW5100SnVirtualDns);
            d.writeValueAt(socketReg(2, kW5100SnCr), kW5100SnCrOpen);
            assert(d.readValueAt(socketReg(2, kW5100SnDipr0)) == 0x00);
        }
    };
    assert(countLines(captureStderr(dnsOpenLoop, bare), "virtual DNS is unavailable (no resolver)") == 1);
    bare.setVirtualDnsEnabled(false);
    assert(countLines(captureStderr(dnsOpenLoop, bare), "virtual DNS is disabled") == 1);
    assert(bare.socketInfo(2).status == kW5100SnSrClosed);
#else
    refusalLoop(device);
#endif

    std::printf("  refusal loops logged once per cause: OK\n");
}

} // namespace

// DISCON with peer data still unread: the host's plain close sent a reset, not
// the chip's FIN (bug hunt 2026-12-30). On a real loopback pair.
void testFinishSendsAFinPastUnreadData()
{
#if POM2_HAS_SOCKETS
    ensureSocketStack();                 // first in main: nothing has started Winsock yet
    socket_t lis = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_c len = sizeof at;
    assert(isValidSocket(lis) && ::bind(lis, reinterpret_cast<sockaddr*>(&at), len) == 0 &&
           ::listen(lis, 1) == 0 &&
           ::getsockname(lis, reinterpret_cast<sockaddr*>(&at), &len) == 0);
    auto factory = makeHostW5100SocketFactory();
    auto guest = factory->open(W5100SocketKind::Tcp);
    assert(guest && guest->connect(at.sin_addr.s_addr, at.sin_port) != W5100ConnectResult::Failed);
    socket_t peer = ::accept(lis, nullptr, nullptr);
    assert(isValidSocket(peer));
    disableSigpipe(peer);
    while (guest->pollConnect() == W5100ConnectResult::InProgress) {}
    const std::string sent(5000, 'x');
    assert(sendSocket(peer, reinterpret_cast<const uint8_t*>(sent.data()), sent.size()) == 5000);
    uint8_t one = 0;
    while (guest->receive(&one, 1).status == W5100IoStatus::WouldBlock) {}   // it has arrived
    guest->finish();
    guest.reset();
    char c = 0;
    assert(recvSocket(peer, &c, 1) == 0 && "the peer reads a FIN, not a reset");
    closeHostSocket(peer);
    closeHostSocket(lis);
    std::printf("  DISCON past unread data ends in a FIN: OK\n");
#endif
}

int main()
{
    testFinishSendsAFinPastUnreadData();
    std::printf("W5100 host-socket seam\n");
    testFullReceiveRing();
    testOpenUsesInjectedFactory();
    testConnectInProgressParksInSynSent();
    testConnectRefusedClosesSocket();
    testResetWhileReceivingRaisesDiscon();
    testMaskedTxPointersSendOnlyTheStagedBytes();
    testLoopbackDestinationIsRefused();
    testLoopbackDatagramIsRefused();
    testDisconFlushesThePendingTail();
    testDisconFromCloseWaitFlushesThePendingTail();
    testDisconTailFailureRaisesTimeout();
    testFailedTcpSendRaisesTimeout();
    testStalledPeerRaisesTimeout();
    testListenOnALiveSocketIsIgnored();
    testReceiveWithoutReadingRsr();
    testLargeUdpSendIsCut();
    testDiscardedDatagramKeepsTheSocket();
    testLocalPortPolicy();
    testListenWarnsOncePerSocket();
    testListenAcceptAndPolicy();
    testVirtualDnsNamesAreValidated();
    testRefusalsWarnOncePerCause();
    std::printf("OK\n");
    return 0;
}
