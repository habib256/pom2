// POM2 — GPL-3.0-or-later
//
// session_cards_net — the cards wired to the outside world in a session:
// 42 Uthernet I (CS8900A), 43 Uthernet II (W5100), 44 FujiNet relay, and the
// Super Serial Card's session form (serial kind 7) with a live link.
//
// The rule they all follow (docs/session-format.md, "The cable is
// unplugged"): the card's bus-visible state round-trips, the host side of its
// cable does not, and the guest finds the card as if the cable had been
// pulled at the save and plugged back in at the load. Each card: save -> load
// into a fresh machine -> save again gives the same bytes; the guest sees the
// unplug the way the device already reports a lost link; the side-by-side
// continuation where there is no host side to lose; malformed records are
// refused with the machine untouched.
//
// No real network: the W5100's host sockets come from a fake factory, the
// Ethernet backends are POM2's in-process loopback / none, the SSC's
// transport is a fake that opens nothing, and no FujiNet link is started.

#include "Cs8900aDevice.h"
#include "EmulationController.h"
#include "FujiNetCard.h"
#include "FujiNetCardFactory.h"
#include "Memory.h"
#include "NetworkBackend.h"
#include "SessionArchive.h"
#include "SessionMachine.h"
#include "SessionSnapshot.h"
#include "SuperSerialCard.h"
#include "SuperSerialTransport.h"
#include "SystemProfile.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "W5100Device.h"
#include "W5100HostSockets.h"
#include "W5100Socket.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <vector>

using namespace pom2;
namespace {
using Blob = std::vector<uint8_t>;
using Card = SessionArchive::Card;

std::unique_ptr<EmulationController> machine(SystemProfile profile)
{
    auto c = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    const auto& cfg = profileConfig(profile);
    c->setMachineId(snapshotMachineId(profile));
    c->setVideoStandard(cfg.videoStandard);
    c->cpu().setCpuMode(cfg.defaultCpu);
    c->memory().setIIEMode(cfg.iieMode);
    return c;
}

SessionArchive capture(EmulationController& c)
{
    SessionArchive s; std::string e; auto state = c.lockState();
    if (!captureSession(s, state.cpu(), state.memory(), c.machineId(), e)) {
        std::fprintf(stderr, "capture: %s\n", e.c_str()); assert(false);
    }
    return s;
}

Blob encode(const SessionArchive& s)
{
    Blob bytes; std::string e;
    assert(encodeSessionArchive(s, bytes, e));
    SessionArchive decoded; assert(decodeSessionArchive(bytes, decoded, e));
    Blob again; assert(encodeSessionArchive(decoded, again, e));
    assert(again == bytes);
    return bytes;
}

void requireLoad(EmulationController& c, const SessionArchive& s)
{
    std::string e;
    if (!reconstructSession(c, s, e)) { std::fprintf(stderr, "load: %s\n", e.c_str()); assert(false); }
}

void requireRefused(EmulationController& c, const SessionArchive& s, const char* what)
{
    const Blob before = encode(capture(c));
    std::string e;
    if (reconstructSession(c, s, e)) { std::fprintf(stderr, "accepted: %s\n", what); assert(false); }
    assert(!e.empty());
    assert(encode(capture(c)) == before);
}

template <typename T> T* at(EmulationController& c, int slot)
{
    auto* card = dynamic_cast<T*>(c.memory().slotBus().peripheral(slot));
    assert(card);
    return card;
}

// ── A host socket layer that opens nothing ──────────────────────────────────
struct FakeNet {
    std::deque<uint8_t> toGuest;          // what the TCP "peer" sends next
    Blob fromGuest;
    int opened = 0, bound = 0, listened = 0, connected = 0;
};
class FakeSocket final : public W5100HostSocket {
public:
    FakeSocket(FakeNet& net, W5100SocketKind kind) : net_(net), kind_(kind) {}
    W5100ConnectResult connect(uint32_t /*address*/, uint16_t /*port*/) override
    {
        ++net_.connected;
        return W5100ConnectResult::Connected;
    }
    W5100ConnectResult pollConnect() override { return W5100ConnectResult::Connected; }
    W5100ReceiveResult receive(uint8_t* data, std::size_t capacity) override
    {
        W5100ReceiveResult r;
        if (kind_ != W5100SocketKind::Tcp || net_.toGuest.empty()) { r.status = W5100IoStatus::WouldBlock; return r; }
        while (r.bytes < capacity && !net_.toGuest.empty()) {
            data[r.bytes++] = net_.toGuest.front(); net_.toGuest.pop_front();
        }
        r.status = W5100IoStatus::Ok;
        return r;
    }
    W5100SendResult send(const uint8_t* data, std::size_t size, uint32_t, uint16_t, W5100SendMode) override
    {
        net_.fromGuest.insert(net_.fromGuest.end(), data, data + size);
        return { W5100IoStatus::Ok, size };
    }
    bool writable() const override { return true; }
    bool bind(uint16_t /*port*/) override { ++net_.bound; return true; }
    bool listen(uint16_t /*port*/) override { ++net_.listened; return true; }
    W5100ConnectResult accept(uint32_t&, uint16_t&) override { return W5100ConnectResult::InProgress; }
private:
    FakeNet& net_;
    W5100SocketKind kind_;
};
class FakeFactory final : public W5100SocketFactory {
public:
    explicit FakeFactory(FakeNet& net) : net_(net) {}
    std::unique_ptr<W5100HostSocket> open(W5100SocketKind kind) override
    {
        ++net_.opened;
        return std::make_unique<FakeSocket>(net_, kind);
    }
private:
    FakeNet& net_;
};

// The guest's view of a W5100 in slot 3: the indirect window at $C0B4-$C0B7.
struct W5 {
    Memory& m;
    void at(uint16_t a) {
        if (!(m.memRead(0xC0B4) & kW5100MrInd)) m.memWrite(0xC0B4, kW5100MrInd);
        m.memWrite(0xC0B5, uint8_t(a >> 8)); m.memWrite(0xC0B6, uint8_t(a)); }
    void w(uint16_t a, uint8_t v) { at(a); m.memWrite(0xC0B7, v); }
    uint8_t r(uint16_t a) { at(a); return m.memRead(0xC0B7); }
    void w16(uint16_t a, uint16_t v) { w(a, uint8_t(v >> 8)); w(uint16_t(a + 1), uint8_t(v)); }
    uint16_t r16(uint16_t a) { const uint8_t hi = r(a); return uint16_t((hi << 8) | r(uint16_t(a + 1))); }
    uint16_t sock(int s, uint8_t reg) const { return uint16_t(0x0400 + s * 0x100 + reg); }
    void command(int s, uint8_t c) { w(sock(s, kW5100SnCr), c); }
};

// Offsets inside the Uthernet II's session state (W5100Device.h layout).
constexpr size_t kW5Regs = 7 + (kW5100Uport1 + 1);                      // socket 0 registers
size_t w5Socket(int s) { return W5100Device::kSessionStateBytes - 24 + size_t(s) * 6; }

void uthernet2()
{
    std::puts("uthernet2 (kind 43): the W5100 with its cable pulled");
    constexpr auto profile = SystemProfile::AppleIIe;
    auto source = machine(profile);
    FakeNet net1;
    {
        auto card = std::make_unique<UthernetIICard>(3);
        card->chip().setSocketFactory(std::make_unique<FakeFactory>(net1));
        card->chip().setAllowLoopback(true);           // the source's user opted in: LISTEN runs
        card->setBackend(std::make_unique<LoopbackNetworkBackend>());
        source->memory().slotBus().plug(3, std::move(card));
    }
    source->setVideoStandard(profileConfig(profile).videoStandard);
    W5 g{source->memory()};
    // S0: TCP to a peer; it sends "HELLO WORLD", the guest reads five bytes.
    g.w(g.sock(0, kW5100SnMr), kW5100SnMrTcp);
    g.command(0, kW5100SnCrOpen);
    for (int i = 0; i < 4; ++i) g.w(uint16_t(g.sock(0, kW5100SnDipr0) + i), uint8_t(i == 0 ? 192 : i == 1 ? 0 : i == 2 ? 2 : 10));
    g.w16(g.sock(0, kW5100SnDport0), 23);
    g.command(0, kW5100SnCrConnect);
    assert(g.r(g.sock(0, kW5100SnSr)) == kW5100SnSrEstablished);
    for (char ch : std::string("HELLO WORLD")) net1.toGuest.push_back(uint8_t(ch));
    assert(g.r16(g.sock(0, kW5100SnRxRsr0)) == 11);
    std::string got;
    for (uint16_t i = 0; i < 5; ++i) got += char(g.r(uint16_t(kW5100RxBase + i)));
    assert(got == "HELLO");
    g.w16(g.sock(0, kW5100SnRxRd0), 5);
    g.command(0, kW5100SnCrRecv);
    assert(g.r16(g.sock(0, kW5100SnRxRsr0)) == 6);
    for (uint16_t i = 0; i < 4; ++i) g.w(uint16_t(kW5100TxBase + i), uint8_t("PING"[i]));
    g.w16(g.sock(0, kW5100SnTxWr0), 4);
    g.command(0, kW5100SnCrSend);
    assert(std::string(net1.fromGuest.begin(), net1.fromGuest.end()) == "PING");
    // S1: UDP on port 4000. S2: TCP LISTEN on 8080. S3: IPRAW (no host side).
    g.w(g.sock(1, kW5100SnMr), kW5100SnMrUdp); g.w16(g.sock(1, kW5100SnPort0), 4000); g.command(1, kW5100SnCrOpen);
    g.w(g.sock(2, kW5100SnMr), kW5100SnMrTcp); g.w16(g.sock(2, kW5100SnPort0), 8080); g.command(2, kW5100SnCrOpen);
    g.command(2, kW5100SnCrListen);
    g.w(g.sock(3, kW5100SnMr), kW5100SnMrIpRaw); g.command(3, kW5100SnCrOpen);
    assert(g.r(g.sock(1, kW5100SnSr)) == kW5100SnSrUdp);
    assert(g.r(g.sock(2, kW5100SnSr)) == kW5100SnSrListen);
    assert(g.r(g.sock(3, kW5100SnSr)) == kW5100SnSrIpRaw);
    source->memory().advanceCycles(5000);

    const SessionArchive saved = capture(*source);
    const auto& rec = saved.slots[3];
    assert(rec.kind == Card::UthernetII);
    assert(rec.identity == Blob{1});
    assert(rec.state.size() == W5100Device::kSessionStateBytes + 2);
    // The connection is written as its timeout; the peerless sockets go on.
    assert(rec.state[w5Socket(0) + 4] == kW5100SnSrClosed);
    assert(rec.state[w5Socket(0) + 5] & kW5100SnIrTimeout);
    assert(rec.state[w5Socket(0) + 5] & kW5100SnIrCon);           // unacknowledged, kept
    assert(rec.state[w5Socket(1) + 4] == kW5100SnSrUdp);
    assert(rec.state[w5Socket(2) + 4] == kW5100SnSrListen);
    assert(rec.state[w5Socket(3) + 4] == kW5100SnSrIpRaw);
    // The source machine itself is untouched by its capture: still connected.
    assert(g.r(g.sock(0, kW5100SnSr)) == kW5100SnSrEstablished);

    // ── Load into a fresh machine whose host has NOT opted into loopback.
    auto target = machine(SystemProfile::AppleIIPlus);
    requireLoad(*target, saved);
    auto* restored = at<UthernetIICard>(*target, 3);
    assert(encode(capture(*target)) == encode(saved));          // same bytes, before any access
    assert(restored->chip().sessionReattachPending());
    FakeNet net2;
    restored->chip().setSocketFactory(std::make_unique<FakeFactory>(net2));
    W5 t{target->memory()};
    // First access: the host side comes back as a guest OPEN would give it.
    assert(t.r(g.sock(0, kW5100SnSr)) == kW5100SnSrClosed);
    assert(!restored->chip().sessionReattachPending());
    assert(net2.opened == 2);                                  // S1 UDP, S2 TCP
    assert(net2.bound == 1);                                   // S1 claims its port again
    assert(t.r(g.sock(1, kW5100SnSr)) == kW5100SnSrUdp);
    // S2: LISTEN goes through listenSocket's own fence — this host keeps
    // loopback closed, so no listener, and the answer LISTEN always gives.
    assert(net2.listened == 0);
    assert(t.r(g.sock(2, kW5100SnSr)) == kW5100SnSrClosed);
    assert(t.r(g.sock(2, kW5100SnIr)) & kW5100SnIrTimeout);
    assert(t.r(g.sock(3, kW5100SnSr)) == kW5100SnSrIpRaw);
    // S0: closed with TIMEOUT, and the bytes the chip had received still read.
    assert(t.r(g.sock(0, kW5100SnIr)) & kW5100SnIrTimeout);
    assert(t.r(kW5100Ir) & 0x01);
    assert(t.r16(g.sock(0, kW5100SnRxRsr0)) == 6);
    got.clear();
    for (uint16_t i = 5; i < 11; ++i) got += char(t.r(uint16_t(kW5100RxBase + i)));
    assert(got == " WORLD");
    t.w16(g.sock(0, kW5100SnRxRd0), 11);
    t.command(0, kW5100SnCrRecv);
    assert(t.r16(g.sock(0, kW5100SnRxRsr0)) == 0);
    assert(net2.connected == 0);                               // nothing was re-established
    // ... and a new connection opens normally.
    t.w(g.sock(0, kW5100SnIr), 0xFF);
    t.command(0, kW5100SnCrOpen);
    assert(t.r(g.sock(0, kW5100SnSr)) == kW5100SnSrInit);
    t.command(0, kW5100SnCrConnect);
    assert(t.r(g.sock(0, kW5100SnSr)) == kW5100SnSrEstablished);
    assert(net2.connected == 1);

    // ── The slot /IRQ (2026-12-22): the W5100's /INT through the card's 1G07,
    // (IR & IMR) != 0. A session armed with IMR comes back asserted — S0's
    // unacknowledged CON and the TIMEOUT its pulled cable wrote — and the
    // guest's acknowledgement releases it: nothing stays stuck.
    auto armed = saved;
    armed.slots[3].state[7 + kW5100Imr] = 0x0F;                // IMR, a common register
    auto irqTarget = machine(SystemProfile::AppleIIe);
    requireLoad(*irqTarget, armed);
    auto* irqCard = at<UthernetIICard>(*irqTarget, 3);
    assert(irqCard->slotIrqAsserted() && "a restored, unmasked interrupt did not reach the slot");
    FakeNet netIrq;
    irqCard->chip().setSocketFactory(std::make_unique<FakeFactory>(netIrq));
    W5 q{irqTarget->memory()};
    for (int s = 0; s < 4; ++s) q.w(q.sock(s, kW5100SnIr), 0xFF);
    assert(q.r(kW5100Ir) == 0);
    assert(!irqCard->slotIrqAsserted() && "an acknowledged interrupt stayed asserted");
    // The same record with IMR clear: the bits are set, the line is not.
    auto quiet = machine(SystemProfile::AppleIIe);
    requireLoad(*quiet, saved);
    assert(!at<UthernetIICard>(*quiet, 3)->slotIrqAsserted());

    // ── A host that HAS opted in gets its listener back.
    auto opted = machine(SystemProfile::AppleIIe);
    requireLoad(*opted, saved);
    FakeNet net3;
    at<UthernetIICard>(*opted, 3)->chip().setSocketFactory(std::make_unique<FakeFactory>(net3));
    at<UthernetIICard>(*opted, 3)->chip().setAllowLoopback(true);
    W5 o{opted->memory()};
    assert(o.r(g.sock(2, kW5100SnSr)) == kW5100SnSrListen);
    assert(net3.listened == 1);

    // ── `uthernet_slirp_restricted` survives a load (bug hunt 2026-12-22).
    // The load wires the real host factory and resolver (wireNetSessionCard);
    // a restricted host's publish hook (configureUthernetII) must TAKE them
    // away before the first access reopens the saved sockets — it used to
    // only ever add them. Nothing below opens a host socket.
    auto locked = machine(SystemProfile::AppleIIe);
    requireLoad(*locked, saved);
    W5100Device& lc = at<UthernetIICard>(*locked, 3)->chip();
    assert(lc.hasSocketFactory() && lc.hasNameResolver());
    setW5100HostAccess(lc, false);
    assert(!lc.hasSocketFactory() && !lc.hasNameResolver());
    W5 l{locked->memory()};
    assert(l.r(g.sock(1, kW5100SnSr)) == kW5100SnSrClosed);      // S1 UDP not reopened
    assert(l.r(g.sock(2, kW5100SnSr)) == kW5100SnSrClosed);      // S2 LISTEN refused ...
    assert(l.r(g.sock(2, kW5100SnIr)) & kW5100SnIrTimeout);      // ... as LISTEN answers
    assert(l.r(g.sock(3, kW5100SnSr)) == kW5100SnSrIpRaw);       // no host side: goes on
    l.w(g.sock(1, kW5100SnMr), kW5100SnMrUdp); l.command(1, kW5100SnCrOpen);
    assert(l.r(g.sock(1, kW5100SnSr)) == kW5100SnSrClosed);      // a fresh OPEN too
    setW5100HostAccess(lc, true);                                // and back, both ways
    assert(lc.hasSocketFactory() && lc.hasNameResolver());

    // ── The loopback fence on a restored card. A record cannot carry a
    // connection at all ...
    auto bad = saved;
    for (int i = 0; i < 4; ++i) bad.slots[3].state[kW5Regs + 0x0C + size_t(i)] = uint8_t(i == 0 ? 127 : i == 3 ? 1 : 0);
    bad.slots[3].state[w5Socket(0) + 4] = kW5100SnSrEstablished;
    requireRefused(*target, bad, "a socket ESTABLISHED to 127.0.0.1");
    bad.slots[3].state[w5Socket(0) + 4] = kW5100SnSrSynSent;
    requireRefused(*target, bad, "a socket connecting");
    // ... and one that is merely OPEN (legal) connects through the same
    // checkDestination a fresh card's CONNECT does.
    bad.slots[3].state[w5Socket(0) + 4] = kW5100SnSrInit;
    auto fenced = machine(SystemProfile::AppleIIe);
    requireLoad(*fenced, bad);
    FakeNet net4;
    at<UthernetIICard>(*fenced, 3)->chip().setSocketFactory(std::make_unique<FakeFactory>(net4));
    W5 f{fenced->memory()};
    assert(f.r(g.sock(0, kW5100SnSr)) == kW5100SnSrInit);
    f.command(0, kW5100SnCrConnect);
    assert(f.r(g.sock(0, kW5100SnSr)) == kW5100SnSrClosed);
    assert(f.r(g.sock(0, kW5100SnIr)) & kW5100SnIrTimeout);
    assert(net4.connected == 0);                               // never reached the host

    // ── Malformed records: refused, the machine untouched.
    bad = saved; bad.slots[3].state.pop_back();
    requireRefused(*target, bad, "truncated W5100 state");
    bad = saved; bad.slots[3].state.push_back(0);
    requireRefused(*target, bad, "oversized W5100 state");
    bad = saved; bad.slots[3].state[w5Socket(0)] = 0xFF; bad.slots[3].state[w5Socket(0) + 1] = 0xFF;
    requireRefused(*target, bad, "RX write cursor past the ring");
    bad = saved; bad.slots[3].state[w5Socket(0) + 3] = 0x10;    // rxSize 4096 in a 2 KB ring
    requireRefused(*target, bad, "RX size past the ring");
    bad = saved; bad.slots[3].state[7 + kW5100Rmsr] = 0x03;     // S0 takes all 8 KB ...
    bad.slots[3].state[w5Socket(1)] = 1;                        // ... S1 has no ring at all
    requireRefused(*target, bad, "a cursor in a socket with no RX memory");
    bad = saved; bad.slots[3].state[w5Socket(1) + 4] = kW5100SnSrMacRaw;
    requireRefused(*target, bad, "MACRAW outside socket 0");
    bad = saved; bad.slots[3].state[w5Socket(2) + 5] = 0x80;
    requireRefused(*target, bad, "an Sn_IR bit the chip does not have");
    bad = saved; bad.slots[3].state[4] = 0x80;
    requireRefused(*target, bad, "MR soft-reset bit stored");
    bad = saved; bad.slots[3].state[bad.slots[3].state.size() - 1] = 0x08;   // phase 2048
    requireRefused(*target, bad, "poll phase past its interval");
    bad = saved; bad.slots[3].state[0] = 'X';
    requireRefused(*target, bad, "foreign W5100 blob");
    bad = saved; bad.slots[3].identity = {2};
    requireRefused(*target, bad, "unknown Uthernet II identity");
    // The guest's own 16-bit pointers are legal whatever their value, and
    // masked on use: a record with Sn_RX_RD = $FFFF loads and reads safely.
    bad = saved;
    bad.slots[3].state[kW5Regs + kW5100SnRxRd0] = 0xFF; bad.slots[3].state[kW5Regs + kW5100SnRxRd1] = 0xFF;
    auto wild = machine(SystemProfile::AppleIIe);
    requireLoad(*wild, bad);
    at<UthernetIICard>(*wild, 3)->chip().setSocketFactory(std::make_unique<FakeFactory>(net4));
    W5 wl{wild->memory()};
    wl.command(0, kW5100SnCrRecv);
    assert(wl.r16(g.sock(0, kW5100SnRxRsr0)) < 2048);

    // ── In place: the same session loaded over the source keeps the source's
    // host configuration (its fake factory, its opted-in loopback).
    requireLoad(*source, saved);
    const int before = net1.listened;
    assert(g.r(g.sock(2, kW5100SnSr)) == kW5100SnSrListen);
    assert(net1.listened == before + 1);
    assert(g.r(g.sock(0, kW5100SnSr)) == kW5100SnSrClosed);
}

// MACRAW over an in-process loopback: no host socket at all, so nothing is
// lost and the restored machine runs on in lockstep with the original.
void uthernet2SideBySide()
{
    std::puts("uthernet2 MACRAW, side by side");
    constexpr auto profile = SystemProfile::AppleIIe;
    auto source = machine(profile);
    {
        auto card = std::make_unique<UthernetIICard>(3);
        card->setBackend(std::make_unique<LoopbackNetworkBackend>());
        source->memory().slotBus().plug(3, std::move(card));
    }
    source->setVideoStandard(profileConfig(profile).videoStandard);
    auto sendFrame = [](W5& w, uint16_t wr, uint8_t seed) {
        for (uint16_t i = 0; i < 64; ++i) w.w(uint16_t(kW5100TxBase + ((wr + i) & 0x7FF)), uint8_t(seed + i));
        w.w16(w.sock(0, kW5100SnTxWr0), uint16_t(wr + 64));
        w.command(0, kW5100SnCrSend);
    };
    W5 g{source->memory()};
    g.w(g.sock(0, kW5100SnMr), kW5100SnMrMacRaw);
    g.command(0, kW5100SnCrOpen);
    sendFrame(g, 0, 0x10);
    source->memory().advanceCycles(5000);
    source->memory().advanceCycles(777);                        // an odd poll phase
    const SessionArchive saved = capture(*source);
    auto target = machine(SystemProfile::AppleIIPlus);
    requireLoad(*target, saved);
    assert(encode(capture(*target)) == encode(saved));
    at<UthernetIICard>(*target, 3)->setBackend(std::make_unique<LoopbackNetworkBackend>());
    W5 t{target->memory()};
    for (W5* side : { &g, &t }) {
        sendFrame(*side, 64, 0x40);
        side->m.advanceCycles(5000);
    }
    assert(g.r16(g.sock(0, kW5100SnRxRsr0)) == t.r16(g.sock(0, kW5100SnRxRsr0)));
    assert(g.r16(g.sock(0, kW5100SnRxRsr0)) == 2 * 66);          // both frames, each with its length
    assert(encode(capture(*target)) == encode(capture(*source)));

    // Stock W5100, [B] v1.2.8 p. 25. On a replacement card the user's
    // DNS preference is applied after the register file has been restored.
    at<UthernetIICard>(*source, 3)->chip().setVirtualDnsEnabled(false);
    g.w(kW5100Ptimer, 200);
    g.w(kW5100Pmagic, 0xA6);
    const auto programmed = capture(*source);
    requireLoad(*target, programmed);
    auto& restored = at<UthernetIICard>(*target, 3)->chip();
    assert(restored.virtualDnsEnabled() && t.r(kW5100Ptimer) == 0);
    restored.setVirtualDnsEnabled(false);
    assert(t.r(kW5100Ptimer) == 200 && t.r(kW5100Pmagic) == 0xA6);
    restored.setVirtualDnsEnabled(false);
    assert(t.r(kW5100Ptimer) == 200);

    // Stock zero and the old extension marker have the same register
    // byte. The version distinguishes them even with the overlay active.
    g.w(kW5100Ptimer, 0);
    auto zero = capture(*source);
    auto& state = zero.slots[3].state;
    assert(state[3] == 2 && state[7 + kW5100Ptimer] == 0);
    requireLoad(*target, zero);
    auto& chip = at<UthernetIICard>(*target, 3)->chip();
    chip.setVirtualDnsEnabled(true);
    assert(capture(*target).slots[3].state[3] == 2);
    chip.setVirtualDnsEnabled(false);
    assert(t.r(kW5100Ptimer) == 0);
    state[3] = 1;
    requireLoad(*target, zero);
    at<UthernetIICard>(*target, 3)->chip().setVirtualDnsEnabled(false);
    assert(t.r(kW5100Ptimer) == 0x28);
    state[3] = 2;
    state[7 + kW5100Ptimer] = 1;
    requireRefused(*target, zero, "nonzero PTIMER in W5S 2");
    state[3] = 3;
    requireRefused(*target, zero, "unknown W5S version");
}

// ── CS8900A in slot 3: $C0B0-$C0BF. ─────────────────────────────────────────
struct Cs {
    Memory& m;
    void io16(uint8_t reg, uint16_t v) { m.memWrite(uint16_t(0xC0B0 + reg), uint8_t(v)); m.memWrite(uint16_t(0xC0B1 + reg), uint8_t(v >> 8)); }
    void pp(uint16_t addr, uint16_t v) { io16(0x0A, addr); io16(0x0C, v); }
    uint16_t ppRead(uint16_t addr)
    {
        io16(0x0A, addr);
        const uint8_t lo = m.memRead(0xC0BC);
        return uint16_t(lo | (m.memRead(0xC0BD) << 8));
    }
    void transmit(uint8_t seed, uint16_t cmd = 0x00C9)
    {
        io16(0x04, cmd);                                   // TxCMD: after the whole frame
        io16(0x06, 64);                                       // TxLength
        (void)ppRead(0x0138);                                 // BusST: Rdy4TxNOW
        for (int i = 0; i < 64; i += 2) {
            m.memWrite(0xC0B0, uint8_t(seed + i));
            m.memWrite(0xC0B1, uint8_t(seed + i + 1));
        }
    }
    Blob read(int n)
    {
        Blob out;
        for (int i = 0; i < n; ++i) out.push_back(m.memRead(uint16_t(0xC0B0 + (i & 1))));
        return out;
    }
};

void uthernet1()
{
    std::puts("uthernet (kind 42): the CS8900A's buffer survives the cable");
    constexpr auto profile = SystemProfile::AppleIIPlus;
    auto source = machine(profile);
    {
        auto card = std::make_unique<UthernetCard>(3);
        card->setMacAddress({ 0x02, 0x00, 0x11, 0x22, 0x33, 0x44 });
        card->setBackend(std::make_unique<LoopbackNetworkBackend>());
        source->memory().slotBus().plug(3, std::move(card));
    }
    source->setVideoStandard(profileConfig(profile).videoStandard);
    Cs g{source->memory()};
    g.pp(0x0104, 0x0185);                                     // RxCTL: promiscuous + RxOKA
    g.pp(0x0112, 0x00D3);                                     // LineCTL: SerRxON + SerTxON
    g.transmit(0x20);
    g.transmit(0x60);
    source->memory().advanceCycles(5000);                     // both looped back and queued
    auto* chip = &at<UthernetCard>(*source, 3)->chip();
    assert(chip->queuedFrames() == 2);
    (void)g.ppRead(0x0124);                                   // RxEvent: frame 1 into the buffer
    (void)g.read(4 + 10);                                     // status, length, 10 payload bytes
    assert(chip->queuedFrames() == 1);
    source->memory().advanceCycles(333);
    const SessionArchive saved = capture(*source);
    const auto& rec = saved.slots[3];
    assert(rec.kind == Card::UthernetI);
    assert((rec.identity == Blob{ 1, 0x02, 0x00, 0x11, 0x22, 0x33, 0x44 }));

    auto target = machine(SystemProfile::AppleIIe);
    requireLoad(*target, saved);
    auto* restored = at<UthernetCard>(*target, 3);
    assert(encode(capture(*target)) == encode(saved));
    assert(restored->configuredMacAddress() == at<UthernetCard>(*source, 3)->configuredMacAddress());
    assert(restored->chip().queuedFrames() == 1);              // the frame waiting in the chip
    restored->setBackend(std::make_unique<LoopbackNetworkBackend>());   // the host's, plugged back in
    Cs t{target->memory()};
    // Side by side: the rest of frame 1, then frame 2, then a new frame.
    const Blob a1 = g.read(54), b1 = t.read(54);
    assert(a1 == b1);
    (void)g.ppRead(0x0124); (void)t.ppRead(0x0124);
    const Blob a2 = g.read(4 + 64), b2 = t.read(4 + 64);
    assert(a2 == b2);
    assert(a2[4] == 0x60 && a2[5] == 0x61);                   // frame 2's own bytes
    for (Cs* side : { &g, &t }) { side->transmit(0x90); side->m.advanceCycles(5000); }
    assert(encode(capture(*target)) == encode(capture(*source)));

    (void)g.ppRead(0x0124);
    (void)g.read(4 + 64);
    // A held frame keeps the admission filter across an RxCTL change and
    // across a save. Test both directions, including a zero bit on arrival.
    for (bool enabled : {true, false}) {
        for (uint16_t p = 0x0150; p < 0x0158; p += 2) g.pp(p, 0xFFFF);
        g.pp(0x0104, enabled ? 0x0145 : 0x0185);
        g.transmit(0x20);
        g.m.advanceCycles(5000);
        assert(chip->queuedFrames() == 1);
        g.pp(0x0112, 0x0093);
        g.pp(0x0104, enabled ? 0x0185 : 0x0145);
        g.pp(0x0112, 0x00D3);
        const auto held = capture(*source);
        auto copy = machine(SystemProfile::AppleIIe);
        requireLoad(*copy, held);
        assert(encode(capture(*copy)) == encode(held));
        Cs other{copy->memory()};
        const uint16_t status = g.ppRead(0x0124);
        assert((status & 0x03FF) == (enabled ? 0x0344 : 0x0304));
        assert(other.ppRead(0x0124) == status);
        assert(other.read(4 + 64) == g.read(4 + 64));
    }

    // A pending counter report survives a whole-machine save without a
    // staged frame. Reading the ISQ retires it and returns to a v3 blob.
    {
        g.pp(0x0118, 0x0219);
        g.pp(0x010A, 0x100B);
        for (int i = 0; i < 32; ++i) g.transmit(0x20);
        auto pending = capture(*source);
        assert(pending.slots[3].state[8] == 4);
        auto copy = machine(SystemProfile::AppleIIe);
        requireLoad(*copy, pending);
        assert(encode(capture(*copy)) == encode(pending));
        Cs other{copy->memory()};
        assert(other.ppRead(0x0120) == 0x8012);
        assert(other.ppRead(0x0132) == 0x0012);
        assert(capture(*copy).slots[3].state[8] == 3);
        pending.slots[3].state[4 + 4193] = 8;
        requireRefused(*copy, pending, "reserved CS8900A report bit");
    }

    // The local decoder saw an incorrect FCS. Keep the four bytes
    // through a session even if BufferCRC changes before the host read.
    {
        g.pp(0x0118, 0x4219);
        g.pp(0x0102, 0x0803);
        g.pp(0x0104, 0x1085);
        g.transmit(0x20, 0x10C9);
        assert(chip->queuedFrames() == 1);
        g.pp(0x0102, 3);
        auto local = capture(*source);
        auto copy = machine(SystemProfile::AppleIIe);
        requireLoad(*copy, local);
        assert(encode(capture(*copy)) == encode(local));
        Cs other{copy->memory()};
        for (Cs* side : {&g, &other}) {
            assert(side->ppRead(0x0124) == 0x1004);
            assert(side->ppRead(0x0402) == 64);
            assert(side->ppRead(0x0440) == 0x5D5C);
            assert(side->ppRead(0x0442) == 0x5F5E);
        }
        auto& bytes = local.slots[3].state;
        bytes[bytes.size() - 68] = 7;
        bytes.resize(bytes.size() - 57);
        requireRefused(*copy, local, "short frame with an explicit FCS");
    }

    // A session saved before 2026-12-22: the blob is v2 (4193 bytes) and the
    // ISQ flag follows it. Since v3 the flag is the blob's last byte, so the
    // two records differ only in the version; the old one loads the same.
    {
        auto old = saved; old.slots[3].state[4 + 4] = 2;      // A098 v2
        auto again = machine(SystemProfile::AppleIIe);
        requireLoad(*again, old);
        assert(encode(capture(*again)) == encode(saved));
        old.slots[3].state[4 + 4] = 5;
        requireRefused(*again, old, "a CS8900A blob version from the future");
    }

    // Malformed records.
    auto bad = saved; bad.slots[3].state.pop_back();
    requireRefused(*target, bad, "truncated CS8900A state");
    bad = saved; bad.slots[3].state.push_back(0);
    requireRefused(*target, bad, "trailing CS8900A byte");
    const size_t frames = 4 + 4193;                           // isq flag, count, frames...
    bad = saved; bad.slots[3].state[frames] = 2;
    requireRefused(*target, bad, "ISQ flag not a flag");
    bad = saved; bad.slots[3].state[frames + 1] = 0xFF; bad.slots[3].state[frames + 2] = 0xFF;
    requireRefused(*target, bad, "frame count past the record");
    bad = saved; bad.slots[3].state[frames + 3] = 0; bad.slots[3].state[frames + 4] = 0;
    requireRefused(*target, bad, "an empty frame");
    bad = saved; bad.slots[3].state[frames + 3] = 0x00; bad.slots[3].state[frames + 4] = 0x08;
    requireRefused(*target, bad, "a frame longer than Ethernet allows");
    bad = saved; bad.slots[3].state[frames + 5] = 0x20;
    requireRefused(*target, bad, "an IAHash override on a frame without a hash hit");
    bad = saved; bad.slots[3].state[frames + 5] = 0x40;
    requireRefused(*target, bad, "an unknown frame flag");
    bad = saved; bad.slots[3].state[frames + 6] = 64;
    requireRefused(*target, bad, "a hash index past 63");
    bad = saved; bad.slots[3].state[4 + 4151] = 4;            // rxEventReadMask
    requireRefused(*target, bad, "RxEvent read mask past two bits");
    bad = saved; bad.slots[3].state[4 + 4136] ^= 0x10;         // decoded promiscuous flag
    requireRefused(*target, bad, "a filter that is not RxCTL's");
    bad = saved; bad.slots[3].state[bad.slots[3].state.size() - 1] = 0x08;
    requireRefused(*target, bad, "poll phase past its interval");
    bad = saved; bad.slots[3].identity.pop_back();
    requireRefused(*target, bad, "truncated Uthernet I identity");
}

// ── Super Serial Card in slot 2 of a ][+: $C0A8-$C0AB. ──────────────────────
struct SscLink {
    int stops = 0;
};
class FakeSscTransport final : public SuperSerialTransport {
public:
    FakeSscTransport(SuperSerialCard& card, SscLink& link) : card_(card), link_(link) {}
    bool start(uint16_t) override { listening_ = true; card_.onTransportConnected(); return true; }
    void stop() override   // counts the stops that stopped something
    {
        if (!listening_) return;
        ++link_.stops; listening_ = false;
        card_.onTransportDisconnected();
    }
    bool isListening() const override { return listening_; }
    uint16_t port() const override { return 6502; }
private:
    SuperSerialCard& card_;
    SscLink& link_;
    bool listening_ = false;
};

void superSerial()
{
    std::puts("ssc (serial kind 7): saved with its link up");
    constexpr auto profile = SystemProfile::AppleIIPlus;
    auto source = machine(profile);
    SscLink link;
    SuperSerialCard* ssc = nullptr;
    {
        auto card = std::make_unique<SuperSerialCard>(2);
        ssc = card.get();
        card->setTransport(std::make_unique<FakeSscTransport>(*card, link));
        source->memory().slotBus().plug(2, std::move(card));
    }
    source->setVideoStandard(profileConfig(profile).videoStandard);
    Memory& m = source->memory();
    m.memWrite(0xC0AB, 0x1E);                                 // 9600 8N1
    m.memWrite(0xC0AA, 0x09);                                 // DTR on, receiver IRQ on (IRD clear)
    assert(ssc->startListening(6502));                        // a peer connects
    {
        // The session's unplug arrives behind an unread connect IRQ. Both
        // samples must reach the guest even though neither pin is saved live.
        const auto pending = capture(*source);
        auto cold = machine(SystemProfile::AppleIIe);
        requireLoad(*cold, pending);
        assert(encode(capture(*cold)) == encode(pending));
        assert((cold->memory().memRead(0xC0A9) & 0xE0) == 0x80);
        assert((cold->memory().memRead(0xC0A9) & 0xE0) == 0xE0);
        assert((cold->memory().memRead(0xC0A9) & 0xE0) == 0x60);
    }
    (void)m.memRead(0xC0A9);                                  // status: acknowledges the DCD edge
    const uint8_t abc[] = { 'A', 'B', 'C' };
    ssc->deliverRxBytes(abc, 3);
    (void)m.memRead(0xC0A9);
    assert(m.memRead(0xC0A8) == 'A');                         // B and C behind it
    m.memWrite(0xC0A8, 'X');                                  // "sent"
    m.advanceCycles(100);
    assert((m.memRead(0xC0A9) & 0x60) == 0);                  // carrier and DSR: active
    const SessionArchive saved = capture(*source);            // used to be refused
    const auto& rec = saved.slots[2];
    assert(rec.kind == Card::Serial);
    assert(rec.state.size() == 19);
    assert(rec.state[17] == 1 && rec.state[18] == 'B');       // the RDR's byte, not the ring
    assert((rec.state[13] & 0x03) == 0x03);                   // the unplug's DCD|DSR edge
    assert((rec.state[13] & 0xE0) == 0);                      // no older sample, legacy SSC1 encoding
    assert(ssc->clientConnected() && ssc->isListening());     // the capture changed nothing live

    auto target = machine(SystemProfile::AppleIIe);
    requireLoad(*target, saved);
    auto* restored = at<SuperSerialCard>(*target, 2);
    assert(encode(capture(*target)) == encode(saved));
    assert(!restored->clientConnected() && !restored->isListening());
    Memory& t = target->memory();
    const uint8_t status = t.memRead(0xC0A9);
    assert(status & 0x80);                                    // the edge's interrupt
    assert((status & 0x60) == 0x60);                          // no carrier, no DSR: the cable is out
    assert(status & 0x08);                                    // RDRF: B waits
    {
        // B is received data, not a key typed before: turning DTR on keeps it.
        SuperSerialCard fresh(2);
        fresh.setCable(SuperSerialCard::Cable::NullModem);
        assert(fresh.loadSessionState(rec.state.data(), rec.state.size()));
        int takenBack = 0;
        fresh.setKeyboardSink([](uint8_t) {}, [&](uint8_t) { ++takenBack; });
        fresh.deviceSelectWrite(0xA, 0x0B);
        assert((fresh.deviceSelectRead(9) & 0x08) && fresh.deviceSelectRead(8) == 'B' && !takenBack);
    }
    assert(t.memRead(0xC0A8) == 'B');
    assert(!(t.memRead(0xC0A9) & 0x08));                      // C was on the wire
    assert(restored->txQueueDepth() == 0);                    // X went out on the pulled cable
    {
        // A pending line IRQ on a stable cable needs no extra bits. On
        // loading it the levels must still be held across the next edge.
        SuperSerialCard from(2), to(2);
        for (auto* card : {&from, &to}) card->setCable(SuperSerialCard::Cable::NullModem);
        from.deviceSelectWrite(0xA, 0x09);  // DTR on, IRD clear
        from.setCable(SuperSerialCard::Cable::PrinterOffline);
        to.setCable(SuperSerialCard::Cable::PrinterOffline);
        std::vector<uint8_t> legacy, roundTrip;
        from.appendSessionState(legacy);
        assert(legacy.size() == 17 && legacy[13] == 3);
        assert(to.loadSessionState(legacy.data(), legacy.size()));
        to.appendSessionState(roundTrip);
        assert(legacy == roundTrip);
        to.setCable(SuperSerialCard::Cable::NullModem);
        assert((to.deviceSelectRead(9) & 0xE0) == 0xE0);
        assert((to.deviceSelectRead(9) & 0xE0) == 0x80);
        assert((to.deviceSelectRead(9) & 0xE0) == 0);
    }

    // Refusals.
    auto bad = saved; bad.slots[2].state.pop_back();
    requireRefused(*target, bad, "SSC state of 18 bytes");
    bad = saved; bad.slots[2].state[17] = 2;
    requireRefused(*target, bad, "SSC RDR flag not a flag");
    bad = saved; bad.slots[2].state[10] = 4;
    requireRefused(*target, bad, "SSC word length 4");

    // In place, over the machine whose link is still up: the guest state is
    // the session's, the transport stays the host's and keeps running.
    assert(ssc->txQueueDepth() >= 1 && !std::isinf(ssc->nextTxStamp()));   // X, not drained
    requireLoad(*source, saved);
    assert(at<SuperSerialCard>(*source, 2) == ssc);
    assert(ssc->clientConnected() && link.stops == 0);
    assert(m.memRead(0xC0A8) == 'B');
    // The TX ring and its machine-time stamps went together (bug hunt
    // 2026-12-16: the load cleared the bytes and kept the stamps, so a Hayes
    // modem's escape guard read a byte that was no longer there).
    assert(ssc->txQueueDepth() == 0 && std::isinf(ssc->nextTxStamp()));

    // A different machine loaded over it: the listener is joined first, with
    // no lock held, and the load goes through (it used to be refused).
    auto other = machine(SystemProfile::AppleIIe);
    requireLoad(*source, capture(*other));
    assert(link.stops == 1);
    assert(source->memory().slotBus().peripheral(2) == nullptr);
}

// ── FujiNet in slot 7 of a //e. ─────────────────────────────────────────────
void fujinet()
{
    std::puts("fujinet (kind 44): the relay is the host's");
    constexpr auto profile = SystemProfile::AppleIIe;
    auto source = machine(profile);
    {
        auto card = makeFujiNetCard(7, false);
        card->setMemory(&source->memory());
        card->setCpu(&source->cpu());
        source->memory().slotBus().plug(7, std::move(card));
    }
    source->setVideoStandard(profileConfig(profile).videoStandard);
    const SessionArchive saved = capture(*source);
    assert(saved.slots[7].kind == Card::FujiNet);
    assert(saved.slots[7].identity == Blob{1});
    assert((saved.slots[7].state == Blob{ 'F', 'N', 'S', 1 }));

    auto target = machine(SystemProfile::AppleIIPlus);
    requireLoad(*target, saved);
    auto* restored = at<FujiNetCard>(*target, 7);
    assert(encode(capture(*target)) == encode(saved));
    assert(!restored->transportLink().isRunning());
    assert(restored->sessionReplacementReady());
    // A ProDOS READ through the restored card: wired to this machine's bus,
    // and answered as a dropped link is — $28, no device, carry set.
    Memory& t = target->memory();
    t.memWrite(0x42, 0x01); t.memWrite(0x43, 0x70);
    t.memWrite(0x44, 0x00); t.memWrite(0x45, 0x20); t.memWrite(0x46, 0x00); t.memWrite(0x47, 0x00);
    target->cpu().setAccumulator(0x00);
    t.memWrite(0xC0F2, FujiNetCard::kMagicProDOS);
    assert(target->cpu().getAccumulator() == 0x28);

    auto bad = saved; bad.slots[7].state.push_back(0);
    requireRefused(*target, bad, "FujiNet state with a trailing byte");
    bad = saved; bad.slots[7].state[3] = 2;
    requireRefused(*target, bad, "FujiNet state version 2");
    bad = saved; bad.slots[7].identity = {1, 0};
    requireRefused(*target, bad, "FujiNet identity with a configuration");
}
} // namespace

int main()
{
    uthernet2();
    uthernet2SideBySide();
    uthernet1();
    superSerial();
    fujinet();
    std::puts("session_cards_net: OK");
    return 0;
}
