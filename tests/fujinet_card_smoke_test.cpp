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

// FujiNet card smoke test — pins src/FujiNetCard.cpp.
//
// Runs a REAL 6502 through the card's synthesised slot ROM against a FAKE
// FUJINET on loopback, so the whole path is exercised end to end: guest
// instruction → $C0n2 trap → SP-over-SLIP round trip → response written back
// into emulated RAM → registers and flags → RTS.
//
// What is pinned, worst-consequence first:
//
//   1. THE STACK FIXUP, INCLUDING THE PAGE-1 WRAP. A SmartPort call is
//      `JSR $Cn0D` followed by THREE INLINE BYTES (command, then a pointer to
//      the parameter list). The host has to rewrite the pushed return address
//      to step over them, or the ROM's RTS returns straight into the command
//      byte and the guest executes its own parameter list as code.
//
//      The wrap is a separate hazard with the same blast radius: the FujiNet
//      AppleWin fork's `regs.sp` is already a full $01xx address, so it
//      indexes mem[regs.sp + 1]; POM2's getStackPointer() is the 8-bit
//      register, so the $0100 base and the & $FF are mandatory. Written
//      without the mask, a call made with SP near the bottom of the page
//      writes the fixed-up address to $0200 instead of $0100 — corrupting
//      somebody else's memory and leaving the real return address stale.
//      testStackWrapAtPageBoundary is what catches that.
//
//   2. THE BOOT PATH WORKS AND FAILS SAFE. With a peer, block 0 loads to
//      $0800 and runs. WITHOUT one — the common case, since the FujiNet
//      desktop build is a separate program the user may not have started —
//      the ROM must CONTINUE THE AUTOSTART SLOT SCAN instead of erroring,
//      or plugging this card into slot 7 would break booting from the Disk II
//      in slot 6 whenever no FujiNet is running.
//
//   3. A BUS SCAN TERMINATES WITH NO PEER. STATUS unit 0 / code 0 is answered
//      locally, so a guest enumerating the bus gets "0 devices" immediately
//      rather than one full timeout per probe.
//
//   4. THE I/O PAGE IS NEVER USED AS A BUFFER. A parameter list pointing at
//      $C0xx must be refused: "reading memory" there toggles soft switches,
//      so a malformed call could flip the machine's video mode or bank state
//      as a side effect.

#include "Block512Backing.h"
#include "FujiNetCard.h"
#include "FujiNetCardFactory.h"
#include "M6502.h"
#include "Memory.h"
#include "SlipFramer.h"
#include "SocketCompat.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>

#if !POM2_HAS_SOCKETS

int main()
{
    std::puts("SKIP: built without host sockets");
    return 77;   // ctest SKIP_RETURN_CODE
}

#else

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace pom2;

constexpr int      kSlot     = 7;
constexpr uint16_t kSlotRom  = 0xC000 + kSlot * 0x100;
/// $C0(8+slot)2 — where the ROM stores its magic byte.
constexpr uint16_t kTrapAddr = 0xC080 + kSlot * 16 + 2;

// ── Fake FujiNet ─────────────────────────────────────────────────────────

using Handler = std::function<void(const std::vector<uint8_t>&,
                                   std::vector<uint8_t>&)>;

class FakePeer
{
public:
    FakePeer(uint16_t port, Handler h) : handler_(std::move(h))
    {
        ensureSocketStack();
        fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        assert(isValidSocket(fd_));
        sockaddr_in addr{};
        addr.sin_family      = AF_INET;
        addr.sin_port        = hostToNet16(port);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        assert(::connect(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
        th_ = std::thread(&FakePeer::run, this);
    }
    ~FakePeer() { stop(); }

    void stop()
    {
        if (stopped_.exchange(true)) return;
        shutdownBoth(fd_);
        if (th_.joinable()) th_.join();
        closeHostSocket(fd_);
    }

private:
    void run()
    {
        SlipFramer rx;
        uint8_t    buf[1024];
        while (!stopped_.load()) {
            if (waitSocket(fd_, SocketWait::Read, 100) != WaitResult::Ready) continue;
            const iolen_t got = recvSocket(fd_, buf, sizeof(buf));
            if (got <= 0) break;
            for (iolen_t i = 0; i < got; ++i) {
                if (rx.feed(buf[i]) != SlipFramer::Feed::Frame) continue;
                std::vector<uint8_t> wire;
                handler_(rx.frame(), wire);
                if (!wire.empty()) sendSocket(fd_, wire.data(), wire.size());
            }
        }
    }

    Handler           handler_;
    socket_t          fd_ = kInvalidSocket;
    std::thread       th_;
    std::atomic<bool> stopped_{false};
};

void pushResponse(std::vector<uint8_t>& wire, uint8_t seq, uint8_t status,
                  const std::vector<uint8_t>& payload = {})
{
    std::vector<uint8_t> body{ seq, status };
    body.insert(body.end(), payload.begin(), payload.end());
    SlipFramer::encode(body, wire);
}

/// Block 0 shaped like a ProDOS boot block: byte 0 = block count (must be 1),
/// byte 1 = first opcode (must not be BRK). We make it `JMP $0801`, so a
/// successful boot parks the CPU there and the test can see it.
std::vector<uint8_t> bootBlock()
{
    std::vector<uint8_t> b(512, 0x00);
    b[0] = 0x01;                      // block count
    b[1] = 0x4C; b[2] = 0x01; b[3] = 0x08;    // JMP $0801
    for (size_t i = 4; i < b.size(); ++i) b[i] = static_cast<uint8_t>(i & 0xFF);
    return b;
}

/// One block device on unit 1, with a recognisable STATUS payload.
void standardHandler(const std::vector<uint8_t>& req, std::vector<uint8_t>& wire)
{
    if (req.size() < 11) return;
    const uint8_t seq = req[0], cmd = req[1], unit = req[3];

    switch (cmd) {
    case kSpInit:
        // The firmware's model: the last device answers $FF, nothing past it
        // answers at all (FujiNet firmware handle_init @ v1.5.2 a42569f).
        if (unit <= 2) pushResponse(wire, seq, unit == 2 ? kSpEndOfChain : kSpOk);
        return;
    case kSpStatus: {
        const uint8_t code = req[6];
        if (code == 0x03) {
            // Unit 2 is the PRINTER, and it reproduces the firmware's own
            // mislabelling: iwmPrinter::create_dib_reply_packet sets
            // dib.type = SP_TYPE_BYTE_FUJINET_MODEM ($15). If POM2 keyed the
            // printer tap on the type byte instead of the name, this unit
            // would be taken for a modem and nothing would ever reach paper.
            const bool printer = (unit == 2);
            const char* nm = printer ? "PRINTER" : "FUJINET";
            const uint8_t nlen = static_cast<uint8_t>(std::strlen(nm));
            std::vector<uint8_t> dib{ 0xF8, 0x40, 0x06, 0x00, nlen };
            for (int i = 0; i < 16; ++i)
                dib.push_back(i < nlen ? static_cast<uint8_t>(nm[i]) : ' ');
            dib.push_back(printer ? 0x15 : 0x02);      // ← the upstream bug
            dib.push_back(0x00);
            dib.push_back(0x01); dib.push_back(0x00);
            pushResponse(wire, seq, 0x00, dib);
        } else {
            // General status: status byte + 3-byte block count ($0640).
            pushResponse(wire, seq, 0x00, { 0xF8, 0x40, 0x06, 0x00 });
        }
        return;
    }
    case kSpReadBlock: {
        const uint32_t block = static_cast<uint32_t>(req[6]) |
                               (static_cast<uint32_t>(req[7]) << 8) |
                               (static_cast<uint32_t>(req[8]) << 16);
        if (block == 0) { pushResponse(wire, seq, 0x00, bootBlock()); return; }
        std::vector<uint8_t> d(512);
        for (size_t i = 0; i < d.size(); ++i)
            d[i] = static_cast<uint8_t>((block * 5 + i) & 0xFF);
        pushResponse(wire, seq, 0x00, d);
        return;
    }
    case kSpWrite:
        // Accept whatever the guest sends to any character device.
        pushResponse(wire, seq, 0x00);
        return;
    default:
        pushResponse(wire, seq, 0x00);
        return;
    }
}

// ── Machine harness ──────────────────────────────────────────────────────

struct Machine {
    Memory       mem;
    std::unique_ptr<M6502> cpu;
    FujiNetCard* card = nullptr;
    uint16_t     port = 0;

    Machine()
    {
        mem.clearRam();
        mem.resetSoftSwitches();
        cpu = std::make_unique<M6502>(&mem);
        mem.setCpu(cpu.get());
        cpu->hardReset();

        auto c = pom2::makeFujiNetCard(kSlot);
        card = c.get();
        card->setMemory(&mem);
        card->setCpu(cpu.get());
        mem.slotBus().plug(kSlot, std::move(c));
    }

    /// Bring the link up on a free loopback port.
    void startLink()
    {
        // Every peer here answers: a wide budget, so a loaded host's delay is
        // not taken for silence.
        card->transportLink().setTimeoutMs(5000);
        std::string err;
        for (uint16_t p = 19900; p < 19940; ++p) {
            card->transportLink().setTcpMode(p);
            if (card->transportLink().start(err)) { port = p; return; }
        }
        assert(false && "no free test port");
    }

    void run(int cycles)
    {
        int done = 0;
        while (done < cycles) done += cpu->run(64);
    }

    /// Step instruction by instruction until the PC hits `target`.
    ///
    /// Needed rather than "run, then look at the PC" for any target in ROM
    /// space: no Apple II ROM is loaded in this harness, so $D000-$FFFF reads
    /// as zeroes and the Language Card swallows writes — a landmark cannot be
    /// planted at $FABA to make the CPU park there.
    bool runUntilPc(uint16_t target, int maxSteps = 20000)
    {
        for (int i = 0; i < maxSteps; ++i) {
            cpu->run(1);
            if (cpu->getProgramCounter() == target) return true;
        }
        return false;
    }
};

template <typename F>
bool waitFor(F pred, int timeoutMs = 30000)
{
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return pred();
}

/// Lay down `JSR spEntry / cmd / paramPtr` at $0300 with an endless loop as
/// the landing site, and point the CPU at it.
void placeSmartPortCall(Machine& m, uint8_t command, uint16_t paramList)
{
    const uint16_t prodosEntry = kSlotRom + m.mem.memRead(kSlotRom + 0xFF);
    const uint16_t spEntry     = static_cast<uint16_t>(prodosEntry + 3);

    m.mem.memWrite(0x0300, 0x20);                                  // JSR
    m.mem.memWrite(0x0301, static_cast<uint8_t>(spEntry & 0xFF));
    m.mem.memWrite(0x0302, static_cast<uint8_t>(spEntry >> 8));
    m.mem.memWrite(0x0303, command);                               // inline
    m.mem.memWrite(0x0304, static_cast<uint8_t>(paramList & 0xFF));
    m.mem.memWrite(0x0305, static_cast<uint8_t>(paramList >> 8));
    // The landing site: if the fixup is wrong we never get here.
    m.mem.memWrite(0x0306, 0x4C);
    m.mem.memWrite(0x0307, 0x06);
    m.mem.memWrite(0x0308, 0x03);                                  // JMP $0306
    m.cpu->setProgramCounter(0x0300);
}

// ═════════════════════════════════════════════════════════════════════════
// 1. The ROM
// ═════════════════════════════════════════════════════════════════════════
void testRomSignature()
{
    Machine m;

    // The 256-byte page is hand-assembled, and every region declares where it
    // ends (SlotRomAsm.h). A routine that outgrew its budget used to overwrite
    // its neighbour in silence — that is how SmartPortCard's ProDOS STATUS
    // became dead code. The flag says nothing here fits by accident; the byte
    // checks below say the layout is also the layout the callers assume.
    assert(!m.card->romLayoutError());

    // The ProDOS block-device signature POM2's own bootFromSlot validates.
    assert(m.mem.memRead(kSlotRom + 0x01) == 0x20);
    assert(m.mem.memRead(kSlotRom + 0x03) == 0x00);
    assert(m.mem.memRead(kSlotRom + 0x05) == 0x03);
    // $Cn07 = $00 — SmartPort class.
    assert(m.mem.memRead(kSlotRom + 0x07) == 0x00);

    // ProDOS driver entry, and the SmartPort entry EXACTLY three bytes later
    // (the Apple convention every SmartPort caller relies on).
    const uint8_t drvOff = m.mem.memRead(kSlotRom + 0xFF);
    assert(m.mem.memRead(kSlotRom + drvOff) == 0x38);              // SEC
    assert(m.mem.memRead(kSlotRom + drvOff + 3) == 0xA9);          // LDA #imm
    assert(m.mem.memRead(kSlotRom + drvOff + 4) == FujiNetCard::kMagicSmartPort);

    // The trap store must target THIS slot's device-select window.
    bool foundTrap = false;
    for (int i = drvOff; i < drvOff + 16; ++i) {
        if (m.mem.memRead(kSlotRom + i) == 0x8D &&
            m.mem.memRead(kSlotRom + i + 2) == 0xC0) {
            assert(m.mem.memRead(kSlotRom + i + 1) ==
                   static_cast<uint8_t>(kTrapAddr & 0xFF));
            foundTrap = true;
            break;
        }
    }
    assert(foundTrap);

    // Total blocks zeroed on purpose → ProDOS must ask via STATUS.
    assert(m.mem.memRead(kSlotRom + 0xFC) == 0x00);
    assert(m.mem.memRead(kSlotRom + 0xFD) == 0x00);

    std::printf("  ok: ROM signature, entries and trap address\n");
}

// ═════════════════════════════════════════════════════════════════════════
// 2. Boot: with a peer, and (crucially) without one
// ═════════════════════════════════════════════════════════════════════════
void testBootWithPeer()
{
    Machine m;
    m.startLink();
    FakePeer peer(m.port, standardHandler);
    assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));

    // Enter the card the way the autostart scan does.
    m.cpu->setProgramCounter(kSlotRom);
    m.run(20000);

    // Block 0 landed at $0800...
    const auto expect = bootBlock();
    for (size_t i = 0; i < 8; ++i)
        assert(m.mem.memRead(static_cast<uint16_t>(0x0800 + i)) == expect[i]);
    // ...and the boot block is running.
    assert(m.cpu->getProgramCounter() == 0x0801);
    // X must carry the unit byte the ProDOS boot convention expects.
    assert(m.cpu->getXRegister() == static_cast<uint8_t>(kSlot << 4));

    peer.stop();
    m.card->transportLink().stop();
    std::printf("  ok: boots block 0 into $0800 and runs it\n");
}

void testBootWithNoPeerContinuesSlotScan()
{
    Machine m;
    m.startLink();                       // listening, but nobody connects

    // Stage the machine the way the //e autostart scan leaves it just before
    // it JMPs to $Cn00: $00/$01 hold that address and MSLOT holds $Cn.
    m.mem.memWrite(0x0000, 0x00);
    m.mem.memWrite(0x0001, static_cast<uint8_t>(kSlotRom >> 8));
    m.mem.memWrite(0x07F8, static_cast<uint8_t>(kSlotRom >> 8));

    m.cpu->setProgramCounter(kSlotRom);

    // THE assertion: with no FujiNet answering, the card hands the scan back
    // rather than taking over the machine. Without this, a FujiNet card in
    // slot 7 would stop slot 6 from booting whenever the FujiNet is off.
    //
    // $FABA is the Monitor's "keep scanning" entry, so it lives in ROM space
    // that this harness has not loaded — hence stepping to catch the PC on
    // its way through rather than expecting the CPU to settle there.
    assert(m.runUntilPc(0xFABA));

    m.card->transportLink().stop();
    std::printf("  ok: no peer → autostart slot scan continues ($FABA)\n");
}

// NETWORK-006: the message PR#n prints says why. Read back as the printer
// loop does — X counting down from 7 over $CnF0-$CnF7.
std::string romMessage(Machine& m)
{
    std::string text;
    for (int x = 7; x >= 0; --x)
        text.push_back(static_cast<char>(m.mem.memRead(
            static_cast<uint16_t>(kSlotRom + 0xF0 + x)) & 0x7F));
    return text;
}

void testPrNumberSaysNoPeer()
{
    Machine m;
    m.startLink();                       // listening, nobody attached
    assert(romMessage(m) == "NO PEER ");
    FakePeer peer(m.port, standardHandler);
    assert(waitFor([&] { return m.card->link().isConnected(); }));
    assert(romMessage(m) == "FN ERROR");
    peer.stop();
    m.card->transportLink().stop();
    std::printf("  ok: PR#n says NO PEER until a FujiNet attaches\n");
}

// ═════════════════════════════════════════════════════════════════════════
// 3. The SmartPort call: stack fixup, registers, flags
// ═════════════════════════════════════════════════════════════════════════
void testSmartPortStatusCall()
{
    Machine m;
    m.startLink();
    FakePeer peer(m.port, standardHandler);
    assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));

    // Parameter list at $0310: count, unit, payload pointer, status code.
    m.mem.memWrite(0x0310, 0x03);
    m.mem.memWrite(0x0311, 0x01);        // unit 1
    m.mem.memWrite(0x0312, 0x00);        // payload → $4000
    m.mem.memWrite(0x0313, 0x40);
    m.mem.memWrite(0x0314, 0x00);        // status code 0
    placeSmartPortCall(m, kSpStatus, 0x0310);

    m.run(20000);

    // THE stack fixup: execution resumed AFTER the three inline bytes.
    assert(m.cpu->getProgramCounter() == 0x0306);
    // Success, with the transfer length in X/Y and carry clear.
    assert(m.cpu->getAccumulator() == 0x00);
    assert(m.cpu->getXRegister() == 4);
    assert(m.cpu->getYRegister() == 0);
    assert((m.cpu->getStatusRegister() & M6502::Status::C) == 0);
    // The peer's status payload really landed in guest RAM.
    assert(m.mem.memRead(0x4000) == 0xF8);
    assert(m.mem.memRead(0x4001) == 0x40);
    assert(m.mem.memRead(0x4002) == 0x06);

    peer.stop();
    m.card->transportLink().stop();
    std::printf("  ok: SmartPort STATUS — stack fixup, payload, A/X/Y, carry\n");
}

void testSmartPortReadBlock()
{
    Machine m;
    m.startLink();
    FakePeer peer(m.port, standardHandler);
    assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));

    m.mem.memWrite(0x0310, 0x03);
    m.mem.memWrite(0x0311, 0x01);
    m.mem.memWrite(0x0312, 0x00);        // buffer → $2000
    m.mem.memWrite(0x0313, 0x20);
    m.mem.memWrite(0x0314, 0x07);        // block $000007, little-endian
    m.mem.memWrite(0x0315, 0x00);
    m.mem.memWrite(0x0316, 0x00);
    placeSmartPortCall(m, kSpReadBlock, 0x0310);

    m.run(20000);

    assert(m.cpu->getProgramCounter() == 0x0306);
    assert(m.cpu->getAccumulator() == 0x00);
    assert(m.cpu->getXRegister() == 0x00);
    assert(m.cpu->getYRegister() == 0x02);      // 512 bytes
    for (int i = 0; i < 512; ++i)
        assert(m.mem.memRead(static_cast<uint16_t>(0x2000 + i)) ==
               static_cast<uint8_t>((7 * 5 + i) & 0xFF));

    peer.stop();
    m.card->transportLink().stop();
    std::printf("  ok: SmartPort READ BLOCK — 512 bytes into guest RAM\n");
}

void testStackWrapAtPageBoundary()
{
    Machine m;
    m.startLink();
    FakePeer peer(m.port, standardHandler);
    assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));

    m.mem.memWrite(0x0310, 0x03);
    m.mem.memWrite(0x0311, 0x01);
    m.mem.memWrite(0x0312, 0x00);
    m.mem.memWrite(0x0313, 0x40);
    m.mem.memWrite(0x0314, 0x00);
    placeSmartPortCall(m, kSpStatus, 0x0310);

    // SP = $01: the JSR pushes across the bottom of page 1, so the return
    // address ends up at $0100/$0101 and the handler's index wraps. Computed
    // without the & $FF mask, the fixup would be written to $0200 instead —
    // clobbering RAM and leaving the stale address on the stack.
    m.cpu->setStackPointer(0x01);
    // Anything at $0200 would be corrupted by the un-masked form; watch it.
    m.mem.memWrite(0x0200, 0x5A);
    m.mem.memWrite(0x0201, 0xA5);

    m.run(20000);

    assert(m.cpu->getProgramCounter() == 0x0306);      // fixup still correct
    assert(m.mem.memRead(0x0200) == 0x5A);             // and nothing else touched
    assert(m.mem.memRead(0x0201) == 0xA5);

    peer.stop();
    m.card->transportLink().stop();
    std::printf("  ok: stack fixup wraps inside page 1 (SP = $01)\n");
}

// ═════════════════════════════════════════════════════════════════════════
// 4. Behaviour with no peer
// ═════════════════════════════════════════════════════════════════════════
void testDeviceCountWithoutPeer()
{
    Machine m;
    m.startLink();

    m.mem.memWrite(0x0310, 0x03);
    m.mem.memWrite(0x0311, 0x00);        // unit 0 = the bus itself
    m.mem.memWrite(0x0312, 0x00);
    m.mem.memWrite(0x0313, 0x40);
    m.mem.memWrite(0x0314, 0x00);        // status code 0 = device count
    placeSmartPortCall(m, kSpStatus, 0x0310);

    m.run(20000);

    assert(m.cpu->getProgramCounter() == 0x0306);
    assert(m.cpu->getAccumulator() == 0x00);     // success...
    assert(m.mem.memRead(0x4000) == 0x00);       // ...with zero devices
    assert(m.cpu->getXRegister() == 8);
    // Answered locally: a bus-scan probe must never become a link call.
    //
    // This was a stopwatch (`assert(ms < 100)` around the run above), and the
    // stopwatch could not measure what its comment claimed: with no peer
    // attached, `SpOverSlipLink::transact` returns on `!transport_->isOpen()`
    // BEFORE the 250 ms wait, so the "network timeout per probe" failure mode
    // is unreachable in this test. All the bound could ever react to was host
    // speed — and it duly fired under a valgrind run of the suite, on a path
    // with nothing network about it. The link's own counters state the
    // intended property directly, and no slowdown can perturb them.
    const auto stats = m.card->transportLink().stats();
    assert(stats.calls == 0);
    assert(stats.timeouts == 0);
    assert(m.card->localCount() == 1);

    m.card->transportLink().stop();
    std::printf("  ok: device-count probe answered locally, no peer needed\n");
}

// An extended call ($40-$7F) carries a FOUR-byte list pointer, so five
// inline bytes follow the JSR (IIgs Firmware Reference, SmartPort chapter).
// The card stepped the return address by 3 for every call, so the RTS landed
// in the pointer's high bytes — $00 = BRK. It must answer "bad command" and
// return past all five.
void testExtendedCallReturnsPastFiveBytes()
{
    Machine m;
    m.startLink();
    placeSmartPortCall(m, 0x40, 0x0310);           // extended STATUS
    m.mem.memWrite(0x0306, 0x00);                  // pointer bytes 3-4
    m.mem.memWrite(0x0307, 0x00);
    m.mem.memWrite(0x0308, 0x4C);
    m.mem.memWrite(0x0309, 0x08);
    m.mem.memWrite(0x030A, 0x03);                  // JMP $0308
    m.run(20000);
    assert(m.cpu->getProgramCounter() == 0x0308 &&
           "extended call must return past the 5 inline bytes");
    assert(m.cpu->getAccumulator() == kSpBadCommand);
    m.card->transportLink().stop();
    std::printf("  ok: extended call refused, returns past 5 inline bytes\n");
}

// ═════════════════════════════════════════════════════════════════════════
//  The built-in N: has to be FINDABLE, and it must not shadow anything
// ═════════════════════════════════════════════════════════════════════════
//
// A SmartPort chain is contiguous 1..N and what unit 0 answers is a COUNT,
// not a highest-unit number. Every standard chain walk stops at the first
// unit that answers "no device", so a device parked past the peer's last one
// is invisible to the very scan meant to find it — which is what a fixed unit
// 11 did: with no peer the guest probed unit 1, got nothing, and stopped.
void testBuiltInNetworkIsInsideTheChain()
{
    Machine m;
    m.card->setBuiltInNetwork(true);
    m.startLink();                       // listening, but nobody connects

    // Unit 0 / code 0 — the bus scan.
    m.mem.memWrite(0x0310, 0x03);
    m.mem.memWrite(0x0311, 0x00);
    m.mem.memWrite(0x0312, 0x00);
    m.mem.memWrite(0x0313, 0x40);
    m.mem.memWrite(0x0314, 0x00);
    placeSmartPortCall(m, kSpStatus, 0x0310);
    m.run(20000);

    assert(m.cpu->getAccumulator() == 0x00);
    // ONE device, not eleven: the count must be a count.
    assert(m.mem.memRead(0x4000) == 0x01);

    // And unit 1 must be the network device — the DIB names it, so a guest
    // that walks the chain finds it on the first probe.
    m.mem.memWrite(0x0310, 0x03);
    m.mem.memWrite(0x0311, 0x01);        // unit 1
    m.mem.memWrite(0x0312, 0x00);
    m.mem.memWrite(0x0313, 0x41);        // DIB buffer at $4100
    m.mem.memWrite(0x0314, 0x03);        // status code 3 = DIB
    placeSmartPortCall(m, kSpStatus, 0x0310);
    m.run(20000);

    assert(m.cpu->getAccumulator() == 0x00);
    char name[8] = {};
    for (int i = 0; i < 7; ++i) name[i] = static_cast<char>(m.mem.memRead(0x4105 + i));
    assert(std::string(name) == "NETWORK");
    // b7 is "block device" and this is a character device. 0xF8 claimed block
    // device, zero blocks and formattable all at once.
    assert((m.mem.memRead(0x4100) & 0x80) == 0);
    assert(m.mem.memRead(0x4100) == 0x30);         // online, read; writes are not served
    assert(m.mem.memRead(0x4117) == 0x00 && m.mem.memRead(0x4118) == 0x01);   // version

    // The GENERAL status call is not the network status. Answering the latter
    // put $00 in byte 0 whenever nothing was open, and byte 0 is the status
    // byte: b4 clear reads as "offline, no read, no write", so a chain walker
    // concluded the device was dead before ever opening anything.
    m.mem.memWrite(0x0310, 0x03);
    m.mem.memWrite(0x0311, 0x01);
    m.mem.memWrite(0x0312, 0x00);
    m.mem.memWrite(0x0313, 0x42);
    m.mem.memWrite(0x0314, 0x00);        // status code 0 = general status
    placeSmartPortCall(m, kSpStatus, 0x0310);
    m.run(20000);

    assert(m.cpu->getAccumulator() == 0x00);
    assert((m.mem.memRead(0x4200) & 0x10) != 0);   // online, even with nothing open

    // OPEN as fujinet-lib sends it (CONTROL 'O', parameter count 4: the N
    // number follows the code). One connection is served: N2: is refused, not
    // opened over N1:, and an open mode that is not a GET is refused too.
    const auto control = [&](uint8_t code, uint8_t number, uint8_t mode) {
        const std::string spec = "N:HTTP://127.0.0.1:9/";
        m.mem.memWrite(0x4300, static_cast<uint8_t>(spec.size() + 3));
        m.mem.memWrite(0x4301, 0x00);
        m.mem.memWrite(0x4302, mode);
        m.mem.memWrite(0x4303, 0x00);
        for (std::size_t i = 0; i <= spec.size(); ++i)
            m.mem.memWrite(static_cast<uint16_t>(0x4304 + i),
                           static_cast<uint8_t>(spec.c_str()[i]));
        const uint8_t list[] = { 0x04, 0x01, 0x00, 0x43, code, number };
        for (uint16_t i = 0; i < 6; ++i) m.mem.memWrite(0x0310 + i, list[i]);
        placeSmartPortCall(m, kSpControl, 0x0310);
        m.run(20000);
        return m.cpu->getAccumulator();
    };
    const auto errorByte = [&](uint8_t number) {
        const uint8_t list[] = { 0x04, 0x01, 0x00, 0x44, 'S', number };
        for (uint16_t i = 0; i < 6; ++i) m.mem.memWrite(0x0310 + i, list[i]);
        placeSmartPortCall(m, kSpStatus, 0x0310);
        m.run(20000);
        assert(m.cpu->getAccumulator() == 0x00);
        return m.mem.memRead(0x4403);
    };
    assert(control('O', 1, 8) == kSpIoError && errorByte(1) == kNetErrNotImplemented);
    assert(control('O', 1, 4) == kSpOk);
    assert(control('O', 2, 4) == kSpIoError && errorByte(2) == kNetErrNotImplemented);
    assert(control('C', 2, 4) == kSpOk);
    assert(errorByte(1) != kNetErrNotImplemented && "N1: is untouched by N2:");

    // A command the firmware carries out and POM2 does not is refused; one the
    // firmware ignores itself is OK. `a`, `b` = the list's first two bytes.
    const auto command = [&](uint8_t code, uint8_t a, uint8_t b) {
        const uint8_t payload[] = { 0x02, 0x00, a, b };
        for (uint16_t i = 0; i < 4; ++i) m.mem.memWrite(0x4300 + i, payload[i]);
        const uint8_t list[] = { 0x04, 0x01, 0x00, 0x43, code, 0x01 };
        for (uint16_t i = 0; i < 6; ++i) m.mem.memWrite(0x0310 + i, list[i]);
        placeSmartPortCall(m, kSpControl, 0x0310);
        m.run(20000);
        return m.cpu->getAccumulator();
    };
    for (const int code : { 0x20, 0x21, 0x2A, 0x2C, 0xFD, 0xFE, 0x57, 0x50, 0x51 })
        assert(command(static_cast<uint8_t>(code), 'N', ':') == kSpIoError);
    assert(command(0xFC, 1, 1) == kSpIoError && "JSON channel mode");
    assert(command(0xFC, 0, 0) == kSpOk && "protocol mode is the one it is in");
    assert(command(0xFC, 7, 0) == kSpOk && "an unknown mode does nothing there either");
    assert(command('T', 0, 0) == kSpOk && command(0x7A, 0, 0) == kSpOk);
    // HTTP headers: nothing at open mode 4, a real command at open mode 12.
    assert(command('M', 0, 3) == kSpOk);
    assert(control('O', 1, 12) == kSpOk);
    assert(command('M', 0, 3) == kSpIoError && command('M', 0, 0) == kSpOk);

    // None of it involved the link: no peer, no calls, no timeouts.
    const auto stats = m.card->transportLink().stats();
    assert(stats.calls == 0);
    assert(stats.timeouts == 0);

    m.card->transportLink().stop();
    std::printf("  ok: built-in N: sits at unit 1 and answers a scan with no peer\n");
}

// With a peer attached, the built-in device must step out of the way of the
// peer's own chain rather than answer for one of its units.
void testBuiltInNetworkDoesNotShadowThePeer()
{
    Machine m;
    m.card->setBuiltInNetwork(true);
    m.startLink();
    FakePeer peer(m.port, standardHandler);
    assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));

    // The fake peer publishes two devices, neither of them a network device,
    // so the built-in one belongs at unit 3 — past them, not on top of them.
    m.mem.memWrite(0x0310, 0x03);
    m.mem.memWrite(0x0311, 0x00);
    m.mem.memWrite(0x0312, 0x00);
    m.mem.memWrite(0x0313, 0x40);
    m.mem.memWrite(0x0314, 0x00);
    placeSmartPortCall(m, kSpStatus, 0x0310);
    m.run(20000);

    assert(m.cpu->getAccumulator() == 0x00);
    assert(m.mem.memRead(0x4000) == 0x03);   // the peer's 2 + ours

    // Unit 1 is the PEER's. Its DIB must come from the peer, not from us —
    // a network device answering a disk's block reads is ProDOS reporting an
    // I/O error on a perfectly good volume.
    const auto before = m.card->transportLink().stats().calls;
    m.mem.memWrite(0x0310, 0x03);
    m.mem.memWrite(0x0311, 0x01);
    m.mem.memWrite(0x0312, 0x00);
    m.mem.memWrite(0x0313, 0x41);
    m.mem.memWrite(0x0314, 0x03);
    placeSmartPortCall(m, kSpStatus, 0x0310);
    m.run(20000);

    // Forwarded: the call reached the link instead of being answered here.
    assert(m.card->transportLink().stats().calls > before);
    char name[8] = {};
    for (int i = 0; i < 7; ++i) name[i] = static_cast<char>(m.mem.memRead(0x4105 + i));
    assert(std::string(name) != "NETWORK");

    m.card->transportLink().stop();
    std::printf("  ok: built-in N: steps aside for the peer's own units\n");
}

void testForwardedCallWithoutPeerIsNoDevice()
{
    Machine m;
    m.startLink();

    m.mem.memWrite(0x0310, 0x03);
    m.mem.memWrite(0x0311, 0x01);        // a real unit — must be forwarded
    m.mem.memWrite(0x0312, 0x00);
    m.mem.memWrite(0x0313, 0x40);
    m.mem.memWrite(0x0314, 0x00);
    placeSmartPortCall(m, kSpStatus, 0x0310);

    m.run(20000);

    assert(m.cpu->getProgramCounter() == 0x0306);
    assert(m.cpu->getAccumulator() == kSpNoDevice);          // $28
    assert((m.cpu->getStatusRegister() & M6502::Status::C) != 0);  // carry = error

    m.card->transportLink().stop();
    std::printf("  ok: no peer → $28 (no device) with carry set\n");
}

// ═════════════════════════════════════════════════════════════════════════
// 5. The I/O page must never be used as a transfer buffer
// ═════════════════════════════════════════════════════════════════════════
void testIoPageBufferRefused()
{
    Machine m;
    m.startLink();
    FakePeer peer(m.port, standardHandler);
    assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));

    // Point the buffer at $C050 — the TEXT/GRAPHICS soft switch. If the card
    // marshalled through Memory blindly, servicing this call would flip the
    // machine into graphics mode as a side effect of "writing memory".
    m.mem.memWrite(0x0310, 0x03);
    m.mem.memWrite(0x0311, 0x01);
    m.mem.memWrite(0x0312, 0x50);
    m.mem.memWrite(0x0313, 0xC0);
    m.mem.memWrite(0x0314, 0x00);
    m.mem.memWrite(0x0315, 0x00);
    m.mem.memWrite(0x0316, 0x00);
    placeSmartPortCall(m, kSpReadBlock, 0x0310);

    const bool textBefore = m.mem.getDisplayState().textMode;
    m.run(20000);

    assert(m.cpu->getProgramCounter() == 0x0306);
    assert(m.cpu->getAccumulator() == kSpIoError);            // refused, $27
    assert(m.mem.getDisplayState().textMode == textBefore);                 // and inert

    peer.stop();
    m.card->transportLink().stop();
    std::printf("  ok: a buffer inside $C0xx is refused, soft switches untouched\n");
}

void testCardRomBufferRefused()
{
    Machine m;
    m.startLink();
    FakePeer peer(m.port, standardHandler);
    assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));

    // These addresses are peripheral ROM windows, not RAM. A successful
    // STATUS would report bytes transferred even though they never land in
    // a guest buffer; $CFFF can also deselect expansion ROM as a side effect.
    for (const uint16_t buffer : { uint16_t(0xC700), uint16_t(0xC800),
                                   uint16_t(0xCFFF) }) {
        m.mem.memWrite(0x0310, 0x03);
        m.mem.memWrite(0x0311, 0x01);
        m.mem.memWrite(0x0312, static_cast<uint8_t>(buffer));
        m.mem.memWrite(0x0313, static_cast<uint8_t>(buffer >> 8));
        m.mem.memWrite(0x0314, 0x00);
        placeSmartPortCall(m, kSpStatus, 0x0310);
        m.run(20000);

        assert(m.cpu->getProgramCounter() == 0x0306);
        assert(m.cpu->getAccumulator() == kSpIoError);
        assert((m.cpu->getStatusRegister() & M6502::Status::C) != 0);
    }

    // Reading a WRITE BLOCK source from card ROM must fail before the relay
    // receives a block containing firmware bytes instead of guest data.
    const auto callsBefore = m.card->transportLink().stats().calls;
    m.mem.memWrite(0x0312, 0x00);
    m.mem.memWrite(0x0313, 0xC7);
    m.mem.memWrite(0x0315, 0x00);
    m.mem.memWrite(0x0316, 0x00);
    placeSmartPortCall(m, kSpWriteBlock, 0x0310);
    m.run(20000);
    assert(m.cpu->getAccumulator() == kSpIoError);
    assert(m.card->transportLink().stats().calls == callsBefore);

    peer.stop();
    m.card->transportLink().stop();
    std::printf("  ok: card and expansion ROM cannot be transfer buffers\n");
}

void testControlListCannotWrapAddressSpace()
{
    Machine m;
    // CONTROL payload points at $FFFF. Reading its uint16 length used to read
    // the high byte from $0000, then payload+2 wrapped to $0001.
    m.mem.memWrite(0x0310, 0x03);
    m.mem.memWrite(0x0311, 0x01);
    m.mem.memWrite(0x0312, 0xFF);
    m.mem.memWrite(0x0313, 0xFF);
    m.mem.memWrite(0x0314, 0x01);
    // With no peer the loopback fence answers a CONTROL $28 before the list is
    // read (bug hunt 2026-12-22); opened, the call reaches the guard pinned here.
    m.card->setAllowLoopback(true);
    placeSmartPortCall(m, kSpControl, 0x0310);

    m.run(20000);
    assert(m.cpu->getProgramCounter() == 0x0306);
    assert(m.cpu->getAccumulator() == kSpIoError);

    Machine fenced;
    fenced.mem.memWrite(0x0310, 0x03);
    fenced.mem.memWrite(0x0311, 0x01);
    fenced.mem.memWrite(0x0312, 0xFF);
    fenced.mem.memWrite(0x0313, 0xFF);
    fenced.mem.memWrite(0x0314, 0x01);
    placeSmartPortCall(fenced, kSpControl, 0x0310);
    fenced.run(20000);
    assert(fenced.cpu->getProgramCounter() == 0x0306);
    assert(fenced.cpu->getAccumulator() == kSpNoDevice);
    std::printf("  ok: CONTROL list at $FFFF cannot wrap into page zero\n");
}

// ═════════════════════════════════════════════════════════════════════════
// 6. Snapshot blob
// ═════════════════════════════════════════════════════════════════════════
void testSnapshotBlob()
{
    Machine m;
    std::vector<uint8_t> blob;
    m.card->appendSnapshotState(blob);
    assert(blob.size() >= 6);
    assert(blob[0] == 'F' && blob[1] == 'N' && blob[2] == 'E' && blob[3] == 'T');

    // Round trip is a no-op beyond resynchronising the link...
    m.card->loadSnapshotState(blob.data(), blob.size());

    // ...and a foreign blob (a different card was in this slot when the
    // snapshot was taken) must be ignored, not misparsed.
    const uint8_t foreign[6] = { 'X', 'X', 'X', 'X', 0x09, 0x01 };
    m.card->loadSnapshotState(foreign, sizeof(foreign));

    std::printf("  ok: snapshot blob is tagged and ignores foreign data\n");
}


// ═════════════════════════════════════════════════════════════════════════
// 7. Printer tap (phase 2)
// ═════════════════════════════════════════════════════════════════════════
void testPrinterTap()
{
    Machine m;
    m.startLink();
    FakePeer peer(m.port, standardHandler);
    assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));

    // Unit 2 advertises itself with type $15 (MODEM) because the FujiNet
    // firmware mislabels its own printer — the name is what identifies it.
    assert(m.card->hasPrinterUnit());
    assert(m.card->bytesWritten() == 0);

    // A tiny print job in guest RAM, containing the two bytes SLIP has to
    // escape so the whole path is exercised.
    const uint8_t job[] = { 'H', 'i', 0x0D, 0xC0, 0xDB, 0x1B, 'n' };
    for (size_t i = 0; i < sizeof(job); ++i)
        m.mem.memWrite(static_cast<uint16_t>(0x3000 + i), job[i]);

    // SmartPort WRITE: count(4), unit, buffer ptr, byte count, address.
    m.mem.memWrite(0x0310, 0x04);
    m.mem.memWrite(0x0311, 0x02);                 // unit 2 = the printer
    m.mem.memWrite(0x0312, 0x00);                 // buffer → $3000
    m.mem.memWrite(0x0313, 0x30);
    m.mem.memWrite(0x0314, sizeof(job));          // byte count lo
    m.mem.memWrite(0x0315, 0x00);                 // byte count hi
    m.mem.memWrite(0x0316, 0x00);                 // address
    m.mem.memWrite(0x0317, 0x00);
    m.mem.memWrite(0x0318, 0x00);
    placeSmartPortCall(m, kSpWrite, 0x0310);
    m.run(20000);

    assert(m.cpu->getProgramCounter() == 0x0306);
    assert(m.cpu->getAccumulator() == 0x00);

    // The bytes reached POM2's spool, byte-exact, through the same
    // drainSpoolFrom contract PrinterCard uses.
    assert(m.card->bytesWritten() == sizeof(job));
    std::vector<uint8_t> drained;
    const size_t total = m.card->drainSpoolFrom(0, drained);
    assert(total == sizeof(job));
    assert(drained.size() == sizeof(job));
    assert(std::memcmp(drained.data(), job, sizeof(job)) == 0);

    // Incremental drain: from the end yields nothing, and the total is
    // unchanged — this is what stops pumpImageWriter reprinting every frame.
    std::vector<uint8_t> again;
    assert(m.card->drainSpoolFrom(total, again) == total);
    assert(again.empty());

    // A write to a NON-printer unit must not reach paper.
    m.mem.memWrite(0x0311, 0x01);                 // unit 1 = a block device
    placeSmartPortCall(m, kSpWrite, 0x0310);
    m.run(20000);
    assert(m.card->bytesWritten() == sizeof(job));   // unchanged

    peer.stop();
    m.card->transportLink().stop();
    std::printf("  ok: printer tap spools only the printer unit's writes\n");
}

// A WRITE BLOCK that went out on the link is irreversible: it must bump the
// media-write epoch so the rewind ring cannot span it (bug hunt 2026-09-29).
void testWriteBlockBumpsMediaEpoch()
{
    Machine m;
    m.startLink();
    FakePeer peer(m.port, standardHandler);
    assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));
    for (int i = 0; i < 512; ++i) m.mem.memWrite(uint16_t(0x3000 + i), uint8_t(i));
    // WRITE BLOCK: count 3, unit 1, buffer $3000, block 2.
    m.mem.memWrite(0x0310, 0x03); m.mem.memWrite(0x0311, 0x01);
    m.mem.memWrite(0x0312, 0x00); m.mem.memWrite(0x0313, 0x30);
    m.mem.memWrite(0x0314, 0x02); m.mem.memWrite(0x0315, 0x00);
    m.mem.memWrite(0x0316, 0x00);
    const uint64_t before = pom2::mediaWriteEpoch().load();
    placeSmartPortCall(m, kSpWriteBlock, 0x0310);
    m.run(20000);
    assert(pom2::mediaWriteEpoch().load() != before &&
           "a FujiNet WRITE BLOCK left the rewind ring spanning it");
    peer.stop();
    m.card->transportLink().stop();
    std::puts("  WRITE BLOCK bumps the media-write epoch: OK");
}

// ProDOS mirrors SmartPort units 3 and 4 into another slot and calls this
// card's driver with that slot in $43. The decode took bit 7 only, so a
// mirrored S3,D1 READ / FORMAT went to unit 1 (bug hunt 2026-11-07; the same
// fix SmartPortCard took on 2026-10-25, after the Liron's $CC1E).
void testProDosUnitByteKeepsTheSlotBits()
{
    Machine m;
    m.startLink();
    std::atomic<int> lastUnit{-1};
    FakePeer peer(m.port, [&](const std::vector<uint8_t>& req, std::vector<uint8_t>& wire) {
        if (req.size() >= 4 && (req[1] == kSpReadBlock || req[1] == kSpFormat))
            lastUnit.store(req[3]);
        standardHandler(req, wire);
    });
    assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));
    const uint16_t prodosEntry = kSlotRom + m.mem.memRead(kSlotRom + 0xFF);
    auto call = [&](uint8_t cmd, uint8_t unitByte) {
        lastUnit.store(-1);
        m.mem.memWrite(0x42, cmd);
        m.mem.memWrite(0x43, unitByte);
        m.mem.memWrite(0x44, 0x00); m.mem.memWrite(0x45, 0x40);   // buffer $4000
        m.mem.memWrite(0x46, 0x02); m.mem.memWrite(0x47, 0x00);   // block 2
        m.mem.memWrite(0x0300, 0x20);                              // JSR entry
        m.mem.memWrite(0x0301, static_cast<uint8_t>(prodosEntry & 0xFF));
        m.mem.memWrite(0x0302, static_cast<uint8_t>(prodosEntry >> 8));
        m.mem.memWrite(0x0303, 0x4C);                              // JMP $0303
        m.mem.memWrite(0x0304, 0x03); m.mem.memWrite(0x0305, 0x03);
        m.cpu->setProgramCounter(0x0300);
        m.run(20000);
        assert(m.cpu->getProgramCounter() == 0x0303);
        return lastUnit.load();
    };
    constexpr uint8_t own = kSlot << 4;                 // $70: S7
    assert(call(0x01, own) == 1);
    assert(call(0x01, own | 0x80) == 2);
    assert(call(0x01, 0x30) == 3 && "S3,D1: the slot-7 card's unit 3");
    assert(call(0x01, 0xB0) == 4 && "S3,D2: unit 4");
    assert(call(0x03, 0x30) == 3 && "a mirrored FORMAT must not reach unit 1");
    peer.stop();
    m.card->transportLink().stop();
    std::puts("  ProDOS $43 slot bits pick units 3/4: OK");
}

// ═════════════════════════════════════════════════════════════════════════
// Bug hunt 2026-12-03: what the card answers itself, and what it forwards
// ═════════════════════════════════════════════════════════════════════════

/// A peer that records every request it receives.
struct Recorder {
    std::mutex mtx;
    std::vector<std::vector<uint8_t>> reqs;
    void add(const std::vector<uint8_t>& r) { std::lock_guard<std::mutex> lk(mtx); reqs.push_back(r); }
    std::vector<std::vector<uint8_t>> all() { std::lock_guard<std::mutex> lk(mtx); return reqs; }
    void clear() { std::lock_guard<std::mutex> lk(mtx); reqs.clear(); }
    int count(uint8_t cmd)
    {
        std::lock_guard<std::mutex> lk(mtx);
        int n = 0;
        for (const auto& r : reqs) if (r.size() >= 2 && r[1] == cmd) ++n;
        return n;
    }
};

std::vector<uint8_t> dibFor(const char* nm, uint8_t type)
{
    const uint8_t nlen = static_cast<uint8_t>(std::strlen(nm));
    std::vector<uint8_t> dib{ 0x70, 0x00, 0x00, 0x00, nlen };
    for (int i = 0; i < 16; ++i)
        dib.push_back(i < nlen ? static_cast<uint8_t>(nm[i]) : ' ');
    dib.push_back(type); dib.push_back(0x00); dib.push_back(0x01); dib.push_back(0x00);
    return dib;
}

/// Write `plist` at $0310, make the SmartPort call, return A.
uint8_t spCall(Machine& m, uint8_t cmd, const std::vector<uint8_t>& plist)
{
    for (std::size_t i = 0; i < plist.size(); ++i)
        m.mem.memWrite(static_cast<uint16_t>(0x0310 + i), plist[i]);
    placeSmartPortCall(m, cmd, 0x0310);
    m.run(20000);
    assert(m.cpu->getProgramCounter() == 0x0306);
    return m.cpu->getAccumulator();
}

void testOversizePayloadRefused()
{
    Machine m;
    m.startLink();
    Recorder rec;
    FakePeer peer(m.port, [&](const std::vector<uint8_t>& req, std::vector<uint8_t>& wire) {
        rec.add(req); standardHandler(req, wire);
    });
    assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));
    rec.clear();
    // CONTROL with a 768-byte list (one past the peer's 767-byte buffer).
    m.mem.memWrite(0x4000, 0x00); m.mem.memWrite(0x4001, 0x03);
    assert(spCall(m, kSpControl, {0x03, 0x01, 0x00, 0x40, 0x10}) == kSpIoError);
    // WRITE of 768 bytes.
    assert(spCall(m, kSpWrite, {0x04, 0x01, 0x00, 0x40, 0x00, 0x03, 0, 0, 0}) == kSpIoError);
    assert(rec.count(kSpControl) == 0 && rec.count(kSpWrite) == 0);
    // READ of 4096: the peer is asked for 767 at most.
    (void)spCall(m, kSpRead, {0x04, 0x01, 0x00, 0x40, 0x00, 0x10, 0, 0, 0});
    const auto sent = rec.all();
    assert(sent.size() == 1 && sent[0][1] == kSpRead && (sent[0][6] | (sent[0][7] << 8)) == 767);
    // 767 still goes through.
    m.mem.memWrite(0x4000, 0xFF); m.mem.memWrite(0x4001, 0x02);
    assert(spCall(m, kSpControl, {0x03, 0x01, 0x00, 0x40, 0x10}) == kSpOk);
    assert(rec.count(kSpControl) == 1);
    peer.stop();
    m.card->transportLink().stop();
    std::puts("  ok: CONTROL/WRITE over 767 bytes refused locally, 767 forwarded");
}

void testUnitPastTheChainIsAnsweredLocally()
{
    Machine m;
    m.startLink();
    Recorder rec;
    FakePeer peer(m.port, [&](const std::vector<uint8_t>& req, std::vector<uint8_t>& wire) {
        rec.add(req); standardHandler(req, wire);
    });
    assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));
    rec.clear();
    const auto before = m.card->transportLink().stats();
    for (int i = 0; i < 3; ++i)
        assert(spCall(m, kSpStatus, {0x03, 0x05, 0x00, 0x40, 0x00}) == kSpNoDevice);
    // Unit 0 is the SmartPort itself, answered as the Liron firmware does
    // (testUnitZeroAnswersAsTheFirmware): CONTROL code 0 → $1F NOINT.
    assert(spCall(m, kSpControl, {0x03, 0x00, 0x00, 0x40, 0x00}) == kSpNoInterrupt);
    // Guest INIT: answered as the walk saw it — $00, then $FF for the last.
    assert(spCall(m, kSpInit, {0x01, 0x01}) == kSpOk);
    assert(spCall(m, kSpInit, {0x01, 0x02}) == kSpEndOfChain);
    assert(rec.all().empty() && "nothing reached the peer");
    const auto after = m.card->transportLink().stats();
    assert(after.calls == before.calls && after.timeouts == before.timeouts &&
           "no call waited for a reply that never comes");
    assert(m.card->link().isConnected() && "the healthy peer was not dropped");
    // The device-count call is still answered.
    assert(spCall(m, kSpStatus, {0x03, 0x00, 0x00, 0x40, 0x00}) == kSpOk);
    assert(m.mem.memRead(0x4000) == 2);
    peer.stop();
    m.card->transportLink().stop();
    std::puts("  ok: units past the chain, unit 0 and INIT answered locally");
}

/// Unit 0 is the SmartPort itself. [C] Liron ROM (BMOW fpga-disk-controller
/// disasm.asm @ 3148876, .LCC62-.LCCCB) + [B] IIgs Firmware Reference ch. 7
/// p. 117 (OCR): INIT → $00; STATUS code $00 → the count, other codes $21;
/// CONTROL code $00/$01 → $1F, other codes $21; any other call → $11; a
/// command past $09 → $01. The same with no peer and with a known chain,
/// and nothing reaches the peer.
void testUnitZeroAnswersAsTheFirmware()
{
    const auto checkAll = [](Machine& m) {
        assert(spCall(m, kSpInit, {0x01, 0x00}) == kSpOk);
        assert(spCall(m, kSpStatus, {0x04, 0x00, 0x00, 0x40, 0, 1}) == kSpBadParamCount);
        assert(spCall(m, kSpReadBlock, {0x02, 0x00, 0x00, 0x40, 0, 0, 0}) == kSpBadParamCount);
        assert(spCall(m, kSpStatus, {0x03, 0x00, 0x00, 0x40, 0x03}) == kSpBadCtl);
        assert(spCall(m, kSpControl, {0x03, 0x00, 0x00, 0x40, 0x00}) == kSpNoInterrupt);
        assert(spCall(m, kSpControl, {0x03, 0x00, 0x00, 0x40, 0x01}) == kSpNoInterrupt);
        assert(spCall(m, kSpControl, {0x03, 0x00, 0x00, 0x40, 0x04}) == kSpBadCtl);
        assert(spCall(m, kSpReadBlock, {0x03, 0x00, 0x00, 0x40, 0, 0, 0}) == kSpBadUnit);
        assert(spCall(m, kSpWriteBlock, {0x03, 0x00, 0x00, 0x40, 0, 0, 0}) == kSpBadUnit);
        assert(spCall(m, kSpFormat, {0x01, 0x00}) == kSpBadUnit);
        assert(spCall(m, kSpOpen, {0x01, 0x00}) == kSpBadUnit);
        assert(spCall(m, kSpClose, {0x01, 0x00}) == kSpBadUnit);
        assert(spCall(m, kSpRead, {0x04, 0x00, 0x00, 0x40, 1, 0, 0, 0, 0}) == kSpBadParamCount);
        assert(spCall(m, kSpWrite, {0x04, 0x00, 0x00, 0x40, 1, 0, 0, 0, 0}) == kSpBadParamCount);
        assert(spCall(m, 0x0A, {0x01, 0x00}) == kSpBadCommand);
        // The device count is still a success.
        assert(spCall(m, kSpStatus, {0x03, 0x00, 0x00, 0x40, 0x00}) == kSpOk);
    };
    {
        Machine m;
        m.startLink();
        checkAll(m);
        assert(m.card->transportLink().stats().calls == 0);
        m.card->transportLink().stop();
    }
    {
        Machine m;
        m.startLink();
        Recorder rec;
        FakePeer peer(m.port, [&](const std::vector<uint8_t>& req, std::vector<uint8_t>& wire) {
            rec.add(req); standardHandler(req, wire);
        });
        assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));
        rec.clear();
        checkAll(m);
        assert(rec.all().empty() && "unit 0 never reaches the peer");
        assert(m.mem.memRead(0x4000) == 2);
        peer.stop();
        m.card->transportLink().stop();
    }
    std::puts("  ok: unit 0 answers as the Liron firmware ($00/$04/$21/$1F/$11/$01)");
}

/// Three units: two block devices (both DIBs say FUJINET_DISK_0; the names do
/// not matter here) and the MODEM last, answering INIT with $FF — where the
/// MODEM sits in a real chain too (FujiNet-PC v1.5.2, live run 2026-12-04:
/// FUJINET_DISK_0..3, CPM, FN_CLOCK, NETWORK, THE_FUJI, PRINTER, MODEM).
void modemChainHandler(Recorder& rec, const std::vector<uint8_t>& req,
                       std::vector<uint8_t>& wire)
{
    rec.add(req);
    if (req.size() < 11) return;
    const uint8_t seq = req[0], cmd = req[1], unit = req[3];
    if (cmd == kSpInit) {
        if (unit <= 3) pushResponse(wire, seq, unit == 3 ? kSpEndOfChain : kSpOk);
        return;
    }
    if (cmd == kSpStatus && req[6] == 0x03) {
        pushResponse(wire, seq, 0x00, unit == 3 ? dibFor("MODEM", kSpTypeModem)
                                                : dibFor("FUJINET_DISK_0", 0x02));
        return;
    }
    standardHandler(req, wire);
}

void testModemIsFencedByDefault()
{
    Machine m;
    m.startLink();
    Recorder rec;
    FakePeer peer(m.port, [&](const std::vector<uint8_t>& req, std::vector<uint8_t>& wire) {
        modemChainHandler(rec, req, wire);
    });
    assert(waitFor([&] { return m.card->link().deviceCount() == 3; }));
    assert(m.card->link().devices().back().isModem());
    rec.clear();
    // `ATDT127.0.0.1:6503` would go out in a WRITE: refused by default (a
    // FujiNet-PC modem would drop it anyway — the fence is for a build whose
    // modem dials, see FujiNetCard.cpp).
    const char dial[] = "ATDT127.0.0.1:6503\r";
    for (std::size_t i = 0; i < sizeof dial - 1; ++i)
        m.mem.memWrite(static_cast<uint16_t>(0x4000 + i), static_cast<uint8_t>(dial[i]));
    const std::vector<uint8_t> write{0x04, 0x03, 0x00, 0x40,
                                     static_cast<uint8_t>(sizeof dial - 1), 0x00, 0, 0, 0};
    assert(spCall(m, kSpWrite, write) == kSpIoError);
    assert(spCall(m, kSpOpen, {0x01, 0x03}) == kSpIoError);
    m.mem.memWrite(0x4000, 0x00); m.mem.memWrite(0x4001, 0x00);
    assert(spCall(m, kSpControl, {0x03, 0x03, 0x00, 0x40, 0x00}) == kSpIoError);
    // STATUS stays open: it dials nothing.
    assert(spCall(m, kSpStatus, {0x03, 0x03, 0x00, 0x40, 0x00}) == kSpOk);
    assert(rec.count(kSpWrite) == 0 && rec.count(kSpOpen) == 0 && rec.count(kSpControl) == 0);
    // `uthernet_allow_loopback` opens it.
    m.card->setAllowLoopback(true);
    assert(spCall(m, kSpWrite, write) == kSpOk);
    assert(rec.count(kSpWrite) == 1);
    peer.stop();
    m.card->transportLink().stop();
    std::puts("  ok: the peer's MODEM is closed unless the loopback fence is opened");
}

void testNetworkUnitForwarded()
{
    Machine m;
    m.startLink();
    Recorder rec;
    FakePeer peer(m.port, [&](const std::vector<uint8_t>& req, std::vector<uint8_t>& wire) {
        rec.add(req); standardHandler(req, wire);
    });
    assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));
    rec.clear();
    // fujinet-lib's _sp_status_nw: count 4, network unit at cmdList+5.
    assert(spCall(m, kSpStatus, {0x04, 0x01, 0x00, 0x40, 0x53, 0x02}) == kSpOk);
    // _sp_read_nw: count 5, network unit at cmdList+6 (the address's low byte).
    assert(spCall(m, kSpRead, {0x05, 0x01, 0x00, 0x40, 0x10, 0x00, 0x03, 0x00, 0x00}) == kSpOk);
    // The spec's own form stays the spec's.
    assert(spCall(m, kSpStatus, {0x03, 0x01, 0x00, 0x40, 0x00}) == kSpOk);
    const auto reqs = rec.all();
    assert(reqs.size() == 3);
    assert(reqs[0][1] == kSpStatus && reqs[0][2] == 4 && reqs[0][6] == 0x53 && reqs[0][7] == 2);
    assert(reqs[1][1] == kSpRead && reqs[1][2] == 5 && reqs[1][8] == 3);
    assert(reqs[2][2] == 3 && reqs[2][7] == 0);
    peer.stop();
    m.card->transportLink().stop();
    std::puts("  ok: the guest's count (4/5) and its NETWORK unit reach the peer");
}

void testStatusListCeiling()
{
    Machine m;
    m.startLink();
    std::atomic<int> size{600};
    FakePeer peer(m.port, [&](const std::vector<uint8_t>& req, std::vector<uint8_t>& wire) {
        if (req.size() >= 11 && req[1] == kSpStatus && req[6] == 0xF6) {
            pushResponse(wire, req[0], 0x00, std::vector<uint8_t>(size.load(), 0x5A));
            return;
        }
        standardHandler(req, wire);
    });
    assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));
    assert(spCall(m, kSpStatus, {0x03, 0x01, 0x00, 0x40, 0xF6}) == kSpOk);
    assert(m.cpu->getXRegister() == (600 & 0xFF) && m.cpu->getYRegister() == (600 >> 8));
    assert(m.mem.memRead(0x4000 + 599) == 0x5A);
    size.store(768);
    assert(spCall(m, kSpStatus, {0x03, 0x01, 0x00, 0x40, 0xF6}) == kSpIoError);
    peer.stop();
    m.card->transportLink().stop();
    std::puts("  ok: a 600-byte STATUS list is accepted, 768 refused");
}

void testProDosStatusNeedsOnline()
{
    Machine m;
    m.startLink();
    std::atomic<uint8_t> statusByte{0xE8};        // block device, NOT online
    FakePeer peer(m.port, [&](const std::vector<uint8_t>& req, std::vector<uint8_t>& wire) {
        if (req.size() >= 11 && req[1] == kSpStatus && req[6] == 0x00) {
            pushResponse(wire, req[0], 0x00, { statusByte.load(), 0x40, 0x06, 0x00 });
            return;
        }
        standardHandler(req, wire);
    });
    assert(waitFor([&] { return m.card->link().deviceCount() == 2; }));
    const uint16_t prodosEntry = kSlotRom + m.mem.memRead(kSlotRom + 0xFF);
    auto status = [&] {
        m.mem.memWrite(0x42, 0x00);
        m.mem.memWrite(0x43, kSlot << 4);
        m.mem.memWrite(0x0300, 0x20);
        m.mem.memWrite(0x0301, static_cast<uint8_t>(prodosEntry & 0xFF));
        m.mem.memWrite(0x0302, static_cast<uint8_t>(prodosEntry >> 8));
        m.mem.memWrite(0x0303, 0x4C); m.mem.memWrite(0x0304, 0x03); m.mem.memWrite(0x0305, 0x03);
        m.cpu->setProgramCounter(0x0300);
        m.run(20000);
        assert(m.cpu->getProgramCounter() == 0x0303);
        return m.cpu->getAccumulator();
    };
    assert(status() == kSpIoError && "an empty slot is not a 0-block volume");
    statusByte.store(0x70);                       // online, a character device
    assert(status() == kSpIoError);
    statusByte.store(0xF8);
    assert(status() == kSpOk && m.cpu->getXRegister() == 0x40 && m.cpu->getYRegister() == 0x06);
    peer.stop();
    m.card->transportLink().stop();
    std::puts("  ok: ProDOS STATUS needs the online bit");
}

} // namespace

int main()
{
    testRomSignature();
    testBootWithPeer();
    testBootWithNoPeerContinuesSlotScan();
    testPrNumberSaysNoPeer();
    testSmartPortStatusCall();
    testSmartPortReadBlock();
    testStackWrapAtPageBoundary();
    testDeviceCountWithoutPeer();
    testExtendedCallReturnsPastFiveBytes();
    testBuiltInNetworkIsInsideTheChain();
    testBuiltInNetworkDoesNotShadowThePeer();
    testForwardedCallWithoutPeerIsNoDevice();
    testIoPageBufferRefused();
    testCardRomBufferRefused();
    testControlListCannotWrapAddressSpace();
    testSnapshotBlob();
    testPrinterTap();
    testWriteBlockBumpsMediaEpoch();
    testProDosUnitByteKeepsTheSlotBits();
    testOversizePayloadRefused();
    testUnitPastTheChainIsAnsweredLocally();
    testUnitZeroAnswersAsTheFirmware();
    testModemIsFencedByDefault();
    testNetworkUnitForwarded();
    testStatusListCeiling();
    testProDosStatusNeedsOnline();

    std::puts("fujinet_card: OK");
    return 0;
}

#endif // POM2_HAS_SOCKETS
