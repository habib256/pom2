// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// adt_udp — the ADTPro Server's Ethernet transport:
//   1. the datagram format (AdtUdpEnvelope.h) against byte vectors read off
//      ADTPro's source: the server's packet numbers ([D] UDPTransport.java
//      @ 3580637b), the client's requests ([C] ethproto.asm @ 3580637b);
//   2. the server on a REAL UDP socket of the loopback interface (an
//      ephemeral port), through AdtHost's thread: a client that speaks the
//      client's side — CD, DIR, size, a disk received, a disk sent, a
//      VSDrive read and a write in two datagrams, the server stopped and
//      started again on the same port — and the exposure rules (a second
//      client is not heard mid-exchange);
//   3. the virtual host inside the emulated network (AdtGuestUdpBackend):
//      ARP, a request in an Ethernet frame, the answer's frame, other
//      traffic passed through, time taken from the machine's cycles.
// SKIP (77) where the build has no sockets.

#include "TestTempPath.h"
#include "AdtTestClient.h"
#include "DiskBuilder.h"
#include "HostAddresses.h"
#include "NatPacket.h"
#include "NetworkBackend.h"
#include "SocketCompat.h"
#include "adtpro/AdtGuestUdpBackend.h"
#include "adtpro/AdtHost.h"
#include "adtpro/AdtUdpEnvelope.h"
#include "adtpro/AdtUdpLink.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace adttest;
using namespace pom2;

namespace {

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_fail; } } while (0)

#if POM2_HAS_SOCKETS

/// The client's UDP side: one socket, the server's reply read with a
/// timeout, its packet number checked and taken off.
class UdpClient
{
public:
    explicit UdpClient(uint16_t serverPort)
    {
        ensureSocketStack();
        s_ = ::socket(AF_INET, kSockDgram, kIpProtoUdp);
        sockaddr_in any{};
        any.sin_family = AF_INET;
        any.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        (void)::bind(s_, reinterpret_cast<const sockaddr*>(&any), sizeof any);
        to_.sin_family = AF_INET;
        to_.sin_port = htons(serverPort);
        to_.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    }
    ~UdpClient() { closeHostSocket(s_); }

    void send(const Bytes& b)
    {
        (void)sendToSocket(s_, b.data(), b.size(), reinterpret_cast<const sockaddr*>(&to_), sizeof to_);
    }
    /// One reply datagram without its number; empty on a timeout.
    Bytes receive(int timeoutMs = 30000)
    {
        if (waitSocket(s_, SocketWait::Read, timeoutMs) != WaitResult::Ready) return {};
        uint8_t buf[4096];
        const iolen_t n = recvSocket(s_, buf, sizeof buf);
        if (n < 1) return {};
        // [C] ethproto.asm:872-875: a number equal to the last one is a
        // duplicate. The server must never send one.
        if (haveNumber_) CHECK(buf[0] == static_cast<uint8_t>(number_ + 1));
        number_ = buf[0];
        haveNumber_ = true;
        ++datagrams_;
        return Bytes(buf + 1, buf + n);
    }
    Bytes talk(const Bytes& request, int timeoutMs = 30000)
    {
        send(request);
        return receive(timeoutMs);
    }
    uint8_t lastNumber() const { return number_; }
    int datagrams() const { return datagrams_; }

private:
    socket_t    s_ = kInvalidSocket;
    sockaddr_in to_{};
    uint8_t     number_ = 0;
    bool        haveNumber_ = false;
    int         datagrams_ = 0;
};

/// Until `what` holds, at most 30 s: a bound for a loaded machine.
bool waitFor(const std::function<bool()>& what)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!what()) {
        if (std::chrono::steady_clock::now() >= deadline) return what();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

/// The loop's call that a VSDrive write's first datagram arrives in stands
/// still for 3 s (the host was busy). AdtServer::serveOn reports that time at
/// the NEXT call: it was taken for the client's silence, the half request was
/// dropped, and the block that followed was not answered.
void stalledPump(const fs::path& dir)
{
    put(dir / "stall.po", pattern(16 * 512, 9));
    AdtEngine engine;
    AdtEngine::Config cfg;
    cfg.volumes = {(dir / "stall.po").string(), ""};
    cfg.peerIsEmulated = false;
    cfg.datagrams = true;
    std::string error;
    CHECK(engine.open(cfg, error));
    AdtUdpLink::Config udp;
    udp.port = 0;
    AdtUdpLink link(udp);
    const bool open = link.open(error, {});
    CHECK(open);
    if (!open) return;
    UdpClient c(link.status().port);
    const std::atomic<bool> stop{false};
    const auto pumpUntil = [&](const std::function<bool()>& what) {
        return waitFor([&] { return !link.pump(engine, 0.005, stop, error) || what(); }) && error.empty();
    };

    const Bytes block = pattern(512, 42);
    Bytes second = block;
    uint8_t sum = 0;
    for (uint8_t b : block) sum ^= b;
    second.push_back(sum);
    const Bytes first{0xC5, 0x02, 0x07, 0x00, static_cast<uint8_t>(0xC5 ^ 0x02 ^ 0x07)};
    c.send(first);
    CHECK(pumpUntil([&] { return link.status().datagramsIn == 1; }));
    CHECK(link.pump(engine, 3.0, stop, error));
    CHECK(engine.status().dropped == 0);
    c.send(second);
    CHECK(pumpUntil([&] { return link.status().datagramsOut == 1; }));
    CHECK((c.receive() == Bytes{0xC5, 0x02, 0x07, 0x00, sum}));
    // Real silence is still counted: the half alone is given up.
    c.send(first);
    CHECK(pumpUntil([&] { return engine.status().dropped == 1; }));
    link.close();
    engine.close();
}

void socketServer(const fs::path& dir)
{
    const Bytes dsk = pattern(143360, 3);
    put(dir / "game.dsk", dsk);
    put(dir / "vsd.po", pattern(280 * 512, 5));
    fs::create_directories(dir / "SUB");

    AdtServer::Config config;
    config.folder = dir.string();
    config.volumes = {(dir / "vsd.po").string(), ""};
    config.servedBy = "adt_udp";
    AdtUdpLink::Config udp;
    udp.port = 0;                              // any free port

    AdtHost host;
    CHECK(host.startUdp(config, udp));
    CHECK(host.transport() == AdtHost::Transport::Udp);
    CHECK(waitFor([&] { return host.udpStatus().bound || host.state() == AdtHost::State::Failed; }));
    if (host.state() != AdtHost::State::Serving) {
        std::fprintf(stderr, "server: %s\n", host.lastError().c_str());
        CHECK(false);
        return;
    }
    const uint16_t port = host.udpStatus().port;
    CHECK(port != 0);
    CHECK(host.udpStatus().address == "127.0.0.1:" + std::to_string(port));

    {
        UdpClient c(port);
        // ── CD, and the first reply's packet number ─────────────────────
        CHECK((c.talk(request(0xC3, "SUB")) == Bytes{0x00}));
        CHECK(c.lastNumber() == 2);           // [D] UDPTransport.java:47,158
        CHECK((c.talk(request(0xC3, "..")) == Bytes{0x00}));
        CHECK((c.talk(request(0xC3, "..")) == Bytes{0x06}));   // the fence holds here too
        CHECK(waitFor([&] { return !host.udpStatus().peer.empty(); }));
        CHECK(host.udpStatus().peer.rfind("127.0.0.1:", 0) == 0);

        // ── DIR: one 1 KB data packet in one datagram, then its ACK ─────
        {
            const Bytes out = c.talk(request(0xC4, "", {0}));
            std::size_t at = 0;
            uint32_t block = 9;
            Bytes text;
            CHECK(decodePacket(out, at, block, text) && at == out.size());
            CHECK(block == 0 && text.size() == 1024);
            const std::string s(text.begin(), text.end());
            CHECK(s.find("game.dsk\r") != std::string::npos);
            c.send(ack(0x06, 2));             // [C] DIRREPLY1: the ACK names block + 2
            CHECK(c.receive(200).empty());    // nothing follows it
        }

        // ── Receive a disk: size, get at 2 blocks a packet (BAOTbl 1,2:
        //    ethconfig.asm:468), every packet one datagram under 1500 ────
        {
            CHECK((c.talk(request(0xDA, "GAME.DSK")) == Bytes{0x18, 0x01, 0x00}));
            CHECK((c.talk(request(0xC7, "GAME.DSK", {2})) == Bytes{0x00}));
            Bytes got;
            uint32_t expect = 0;
            Bytes out = c.talk(ack(0x06, 0));
            // What the window's progress line reads: blocks, 280 of them.
            CHECK(host.status().unit == AdtEngine::Status::Unit::Blocks && host.status().total == 280);
            bool naked = false;
            while (!out.empty() && expect < 280) {
                CHECK(out.size() + 1 <= adtudp::kMaxDatagram);
                std::size_t at = 0;
                uint32_t block = 0;
                Bytes bytes;
                CHECK(decodePacket(out, at, block, bytes));
                CHECK(block == expect && bytes.size() == 1024);
                if (!naked && block == 8) {   // a NAK: the same packet, a NEW number
                    naked = true;
                    const uint8_t before = c.lastNumber();
                    const Bytes again = c.talk(ack(0x15, 8));
                    CHECK(again == out && c.lastNumber() == static_cast<uint8_t>(before + 1));
                }
                got.insert(got.end(), bytes.begin(), bytes.end());
                expect += 2;
                out = c.talk(ack(0x06, expect), expect < 280 ? 30000 : 300);
            }
            CHECK(expect == 280);
            CHECK(got == diskbuild::dosOrderToProdosOrder(dsk));
            c.send(summary(0));
            CHECK(waitFor([&] { return host.status().transfers == 1; }));
        }
        // More than 256 replies were sent: the number wrapped through 0.
        CHECK(c.datagrams() > 140);

        // ── Send a disk: put, 2 blocks a datagram, saved as a .dsk ──────
        {
            const Bytes original = pattern(143360, 77);
            const Bytes po = diskbuild::dosOrderToProdosOrder(original);
            // The disk just sent is no longer in hand: nothing to show a bar
            // for (bug hunt 2026-12-09: a full bar stayed under "Waiting").
            CHECK(host.status().unit == AdtEngine::Status::Unit::None && host.status().total == 0);
            CHECK(host.status().lastCopied.rfind("Sent ", 0) == 0);   // and its name, with the count
            CHECK((c.talk(request(0xD0, "NEWDISK", {0x18, 0x01})) == Bytes{0x00}));
            CHECK(host.status().unit == AdtEngine::Status::Unit::Blocks && host.status().total == 280 &&
                  host.status().done == 0);
            for (uint32_t b = 0; b < 280; b += 2) {
                const Bytes pkt = dataPacket(po.data() + b * 512, 1024, b);
                if (b == 40) {
                    Bytes bad = pkt;
                    bad[bad.size() - 1] ^= 0xFF;
                    CHECK((c.talk(bad) == Bytes{0x15}));
                }
                CHECK((c.talk(pkt) == Bytes{0x06}));
            }
            c.send(summary(0));
            CHECK(waitFor([&] { return host.status().transfers == 2; }));
            CHECK(slurp(dir / "NEWDISK.dsk") == original);
            CHECK(waitFor([&] { return host.status().unit == AdtEngine::Status::Unit::None; }));
            // A nibble copy counts tracks ([C] the client's 'N', $CE).
            CHECK((c.talk(request(0xCE, "NIB", {0x18, 0x01})) == Bytes{0x00}));
            CHECK(host.status().unit == AdtEngine::Status::Unit::Tracks && host.status().total == 35);
            c.send(home());
            CHECK(waitFor([&] { return host.status().unit == AdtEngine::Status::Unit::None; }));
        }

        // ── VSDrive: a read in one datagram; a write in TWO (the 5-byte
        //    request, then the block and its checksum: vuiidriveio.asm) ──
        {
            const Bytes v = slurp(dir / "vsd.po");
            const Bytes out = c.talk(Bytes{0xC5, 0x01, 0x02, 0x00, static_cast<uint8_t>(0xC5 ^ 0x01 ^ 0x02)});
            CHECK(out.size() == 518 && std::equal(out.begin() + 5, out.begin() + 517, v.begin() + 1024));
            const Bytes block = pattern(512, 42);
            c.send(Bytes{0xC5, 0x02, 0x07, 0x00, static_cast<uint8_t>(0xC5 ^ 0x02 ^ 0x07)});
            Bytes second = block;
            uint8_t sum = 0;
            for (uint8_t b : block) sum ^= b;
            second.push_back(sum);
            const Bytes echo = c.talk(second);
            CHECK((echo == Bytes{0xC5, 0x02, 0x07, 0x00, sum}));
        }

        // ── A second client mid-exchange is not heard; the first still is
        {
            UdpClient other(port);
            other.send(request(0xC3, "SUB"));
            CHECK(waitFor([&] { return host.udpStatus().refused >= 1; }));
            CHECK(other.receive(300).empty());
            CHECK((c.talk(request(0xC3, "/")) == Bytes{0x00}));
        }
        // ── Home: no reply ([C] HOMEREQUEST sets STATE_IDLE) ────────────
        c.send(home());
        CHECK(c.receive(200).empty());
    }

    // ── Stop, and start again on the port just freed ────────────────────
    host.stop();
    CHECK(host.state() == AdtHost::State::Idle);
    CHECK(!host.udpStatus().bound);
    CHECK(slurp(dir / "vsd.po").size() == 280 * 512);
    {
        const Bytes v = slurp(dir / "vsd.po");
        const Bytes block = pattern(512, 42);
        CHECK(std::equal(block.begin(), block.end(), v.begin() + 7 * 512));   // the write was committed
    }
    udp.port = port;
    CHECK(host.startUdp(config, udp));
    CHECK(waitFor([&] { return host.udpStatus().bound || host.state() == AdtHost::State::Failed; }));
    CHECK(host.state() == AdtHost::State::Serving);
    {
        UdpClient c(port);
        CHECK((c.talk(request(0xDA, "NEWDISK.DSK")) == Bytes{0x18, 0x01, 0x00}));
        CHECK(c.lastNumber() == 2);            // a new server counts from the start
        // A second server on the same port is refused, and says so.
        AdtHost second;
        AdtServer::Config folderOnly;
        folderOnly.folder = dir.string();
        CHECK(second.startUdp(folderOnly, udp));
        CHECK(waitFor([&] { return second.state() == AdtHost::State::Failed; }));
        CHECK(second.lastError().find("bind") != std::string::npos);
        CHECK((c.talk(request(0xC3, "SUB")) == Bytes{0x00}));   // the first is untouched
    }
    host.stop();
    // A bad address is an error, not a crash.
    udp.bindAddress = "not-an-address";
    CHECK(host.startUdp(config, udp));
    CHECK(waitFor([&] { return host.state() == AdtHost::State::Failed; }));
    CHECK(host.lastError().find("IPv4") != std::string::npos);
    host.stop();
}

#endif // POM2_HAS_SOCKETS

// ── 3. The virtual host on the emulated Ethernet ─────────────────────────

void guestBackend(const fs::path& dir)
{
    put(dir / "guest.po", pattern(16 * 512, 8));
    uint64_t cycles = 0;
    auto inner = std::make_unique<LoopbackNetworkBackend>();
    LoopbackNetworkBackend* innerRaw = inner.get();
    AdtGuestUdpBackend net(std::move(inner), [&cycles] { return cycles; }, 1020484.0);
    CHECK(net.isValid());
    CHECK(std::string(net.name()).find("10.0.2.65") != std::string::npos);
    AdtEngine::Config cfg;
    cfg.folder = dir.string();
    std::string err;
    CHECK(net.open(cfg, err));

    const nat::Mac guestMac = {0x02, 0x60, 0x8C, 0x01, 0x02, 0x03};
    const nat::Mac serviceMac = AdtGuestUdpBackend::kServiceMac;
    const uint32_t guestIp = 0x0A00020F;      // 10.0.2.15
    uint8_t buf[2048];

    // ARP for the service: answered here, not passed on.
    {
        nat::ArpPacket arp;
        arp.operation = nat::kArpRequest;
        arp.senderMac = guestMac;
        arp.senderIp = guestIp;
        arp.targetIp = AdtGuestUdpBackend::kServiceIp;
        const nat::Bytes f = nat::buildEthernet(nat::kBroadcastMac, guestMac, nat::kEtherTypeArp, nat::buildArp(arp));
        net.transmit(f.data(), static_cast<int>(f.size()));
        CHECK(innerRaw->queued() == 0);
        const int n = net.receive(buf, sizeof buf);
        nat::EthernetFrame eth;
        nat::ArpPacket reply;
        CHECK(n >= 42 && nat::parseEthernet(buf, static_cast<std::size_t>(n), eth) &&
              nat::parseArp(eth.payload, reply));
        CHECK(reply.operation == nat::kArpReply && reply.senderIp == AdtGuestUdpBackend::kServiceIp &&
              reply.senderMac == serviceMac && reply.targetMac == guestMac && eth.destination == guestMac);
        // ARP for somebody else goes to the transport behind.
        arp.targetIp = 0x0A000202;
        const nat::Bytes g = nat::buildEthernet(nat::kBroadcastMac, guestMac, nat::kEtherTypeArp, nat::buildArp(arp));
        net.transmit(g.data(), static_cast<int>(g.size()));
        CHECK(innerRaw->queued() == 1);
        CHECK(net.receive(buf, sizeof buf) == static_cast<int>(g.size()));   // the loopback's echo
    }

    const auto sendUdp = [&](const Bytes& payload, uint32_t toIp, uint16_t toPort) {
        const nat::Bytes udp = nat::buildUdp(guestIp, toIp, 6502, toPort, payload.data(), payload.size());
        const nat::Bytes f = nat::buildEthernet(serviceMac, guestMac, nat::kEtherTypeIpv4,
                                                nat::buildIpv4(guestIp, toIp, nat::kProtoUdp, 7, udp));
        net.transmit(f.data(), static_cast<int>(f.size()));
    };
    /// Poll as the card does until a frame comes back; its UDP payload.
    const auto reply = [&](Bytes& payload) {
        for (int i = 0; i < 2000; ++i) {
            cycles += 2048;
            net.poll();
            const int n = net.receive(buf, sizeof buf);
            if (n > 0) {
                nat::EthernetFrame eth;
                nat::Ipv4Packet ip;
                nat::UdpDatagram udp;
                if (!nat::parseEthernet(buf, static_cast<std::size_t>(n), eth) || !nat::parseIpv4(eth.payload, ip) ||
                    !nat::parseUdp(ip, udp))
                    return false;
                CHECK(eth.destination == guestMac && eth.source == serviceMac);
                CHECK(ip.source == AdtGuestUdpBackend::kServiceIp && ip.destination == guestIp);
                CHECK(udp.sourcePort == 6502 && udp.destinationPort == 6502);
                payload.assign(udp.payload.data, udp.payload.data + udp.payload.size);
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };

    // A size query, in a frame; the answer in a frame, numbered 2.
    {
        sendUdp(request(0xDA, "GUEST.PO"), AdtGuestUdpBackend::kServiceIp, 6502);
        CHECK(innerRaw->queued() == 0);                 // never to the world
        Bytes got;
        CHECK(reply(got));
        CHECK((got == Bytes{0x02, 0x10, 0x00, 0x00}));  // number, 16 blocks, found
        CHECK(net.datagramsIn() == 1 && net.datagramsOut() == 1);
    }
    // A get: every data packet a frame that parses, checksums and all.
    {
        sendUdp(request(0xC7, "GUEST.PO", {2}), AdtGuestUdpBackend::kServiceIp, 6502);
        Bytes got;
        CHECK(reply(got) && (got == Bytes{0x03, 0x00}));
        Bytes image;
        for (uint32_t b = 0; b < 16; b += 2) {
            sendUdp(ack(0x06, b), AdtGuestUdpBackend::kServiceIp, 6502);
            CHECK(reply(got));
            std::size_t at = 1;
            uint32_t block = 0;
            Bytes bytes;
            CHECK(decodePacket(got, at, block, bytes) && block == b);
            image.insert(image.end(), bytes.begin(), bytes.end());
        }
        CHECK(image == slurp(dir / "guest.po"));
    }
    // Another port of the service: dropped, and not passed on. Another
    // host: passed on untouched.
    {
        sendUdp(request(0xDA, "GUEST.PO"), AdtGuestUdpBackend::kServiceIp, 80);
        CHECK(innerRaw->queued() == 0);
        cycles += 2048;
        net.poll();
        CHECK(net.receive(buf, sizeof buf) == 0);
        sendUdp(Bytes{1, 2, 3}, 0x08080808, 53);
        CHECK(innerRaw->queued() == 1);
        CHECK(net.receive(buf, sizeof buf) > 0);
    }
    // Machine time: a half-sent request is dropped after the engine's two
    // seconds of MACHINE time, counted from the cycle source.
    {
        sendUdp(Bytes{0xC1, 0x05}, AdtGuestUdpBackend::kServiceIp, 6502);
        const uint64_t before = net.engine().status().dropped;
        for (int i = 0; i < 100; ++i) { cycles += 2048; net.poll(); }           // 0.2 s
        CHECK(net.engine().status().dropped == before);
        for (int i = 0; i < 1000; ++i) { cycles += 2048; net.poll(); }          // 2 s more
        CHECK(net.engine().status().dropped == before + 1);
    }
    // The MAC a raw socket would ask for.
    {
        MacAddress mac;
        const uint8_t ip[4] = {10, 0, 2, 65};
        uint32_t networkOrder;
        std::memcpy(&networkOrder, ip, 4);
        CHECK(net.resolveMac(networkOrder, mac) && std::memcmp(mac.b, serviceMac.data(), 6) == 0);
    }
    net.close();
    // The transport behind can be taken back.
    CHECK(net.releaseInner().get() == innerRaw);
}

} // namespace

int main()
{
    // ── 1. The envelope ─────────────────────────────────────────────────
    {
        adtudp::PacketNumber n;
        CHECK(n.next() == 2 && n.next() == 3);          // [D] UDPTransport.java:47,158
        for (int i = 0; i < 252; ++i) n.next();
        CHECK(n.last() == 255 && n.next() == 0 && n.next() == 1 && n.next() == 2);
        const Bytes body{0x06};
        CHECK((adtudp::replyDatagram(7, body.data(), body.size()) == Bytes{7, 0x06}));
        const Bytes big(2000, 0xAA);
        bool cut = false;
        const Bytes d = adtudp::replyDatagram(1, big.data(), big.size(), &cut);
        CHECK(cut && d.size() == 1500 && d[0] == 1 && d[1499] == 0xAA);
        CHECK(adtudp::kPort == 6502);                    // [C] uther.asm:73-86
        // The client's own bytes ([C] ethproto.asm): HOMEREQUEST :114-122,
        // PUTACKBLK :350-370 with its pre-computed check bytes.
        CHECK((home() == Bytes{0xC1, 0x00, 0x00, 0xD8, 0x19}));
        CHECK((ack(0x06, 0x0102) == Bytes{0xC1, 0x03, 0x00, 0xCB, 0x09, 0x06, 0x02, 0x01, 0x06 ^ 0x02 ^ 0x01}));
        CHECK((summary(0) == Bytes{0xC1, 0x01, 0x00, 0xD9, 0x19, 0x00, 0x00}));   // PUTFINALACK :387-399
        // Who is answered.
        CHECK(adtudp::isPrivateAddress(0x7F000001) && adtudp::isPrivateAddress(0x0A010203) &&
              adtudp::isPrivateAddress(0xAC100001) && adtudp::isPrivateAddress(0xAC1FFFFF) &&
              adtudp::isPrivateAddress(0xC0A80101) && adtudp::isPrivateAddress(0xA9FE0101));
        CHECK(!adtudp::isPrivateAddress(0x08080808) && !adtudp::isPrivateAddress(0xAC200001) &&
              !adtudp::isPrivateAddress(0xC0A90101) && !adtudp::isPrivateAddress(0x0B000001));
        // What is shown to a person as "this computer's address": a LAN
        // address only — no loopback, no link-local, nothing public — each
        // once, in the system's order.
        CHECK(isLanAddress(0x0A000001) && isLanAddress(0xAC100001) && isLanAddress(0xAC1FFFFE) &&
              isLanAddress(0xC0A80114));
        CHECK(!isLanAddress(0x7F000001) && !isLanAddress(0xA9FE0A0B) && !isLanAddress(0x08080808) &&
              !isLanAddress(0xAC0F0001) && !isLanAddress(0xAC200001) && !isLanAddress(0xC0A70001) &&
              !isLanAddress(0x00000000) && !isLanAddress(0xFFFFFFFF) && !isLanAddress(0xE0000001));
        CHECK((filterLanAddresses({0x7F000001, 0xC0A80114, 0xA9FE0101, 0x0A000005, 0xC0A80114, 0x08080808}) ==
               std::vector<uint32_t>{0xC0A80114, 0x0A000005}));
        CHECK(ipv4Text(0xC0A80114) == "192.168.1.20" && ipv4Text(0x0A000241) == "10.0.2.65");
        // The live list: whatever this computer has, every entry passes
        // the same filter (an empty list is a computer with no network).
        for (const std::string& a : hostLanAddresses()) {
            unsigned o[4] = {0, 0, 0, 0};
            CHECK(std::sscanf(a.c_str(), "%u.%u.%u.%u", &o[0], &o[1], &o[2], &o[3]) == 4);
            CHECK(isLanAddress((o[0] << 24) | (o[1] << 16) | (o[2] << 8) | o[3]));
        }
    }

    const fs::path dir = pom2test::tempDir() / "pom2_adt_udp_test";
    fs::remove_all(dir);
    fs::create_directories(dir / "host");
    fs::create_directories(dir / "guest");

    guestBackend(dir / "guest");
#if POM2_HAS_SOCKETS
    stalledPump(dir / "host");
    socketServer(dir / "host");
#else
    std::printf("adt_udp: no sockets in this build, the socket part is skipped\n");
#endif
    std::error_code ec;
    fs::remove_all(dir, ec);
    if (g_fail) { std::fprintf(stderr, "%d check(s) failed\n", g_fail); return 1; }
    std::printf("adt_udp: OK\n");
    return 0;
}
