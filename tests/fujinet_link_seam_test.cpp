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

// POM2 — FujiNet command-surface seam.
//
// Pins that FujiNetCard talks to a FujiNetLink rather than to SP-over-SLIP
// directly, so card behaviour can be driven with canned SmartPort replies and
// NO socket, helper process or peer.
//
// Everything below was previously reachable only by standing up a real
// SP-over-SLIP peer on loopback: the card's printer-unit detection and its
// printer tap both depend on what the far end reports in its device
// enumeration, which a test had no way to control.
//
// The card now takes its host side by INJECTION, so the seam is structural
// rather than a test hook: every card built here owns a fake link and the
// null transport/network, and has no capacity to open a socket at all. That
// is also what lets FujiNetCard be a DEVICE — a card may not own a thread.

#include "FujiNetCard.h"
#include "FujiNetNetwork.h"
#include "FujiNetTransport.h"
#include "M6502.h"
#include "Memory.h"

#include "fakes/FakeFujiNetLink.h"

#include <memory>

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

namespace {

using namespace pom2;

/// A card wired to a fake peer and to nothing else.
///
/// The fake is OWNED by the card (that is the production ownership shape), so
/// the rig keeps a raw pointer to go on steering it after construction — the
/// enumeration-is-live case depends on mutating the fake mid-test.
struct Rig {
    NullFujiNetTransport  transport;
    NullFujiNetNetwork*   network = nullptr;   // owned by the card
    test::FakeFujiNetLink* fake   = nullptr;   // owned by the card
    std::unique_ptr<FujiNetCard> card;

    explicit Rig(int slot = 7)
    {
        auto link = std::make_unique<test::FakeFujiNetLink>();
        fake = link.get();
        auto net = std::make_unique<NullFujiNetNetwork>();
        network = net.get();
        card = std::make_unique<FujiNetCard>(slot, std::move(link), transport,
                                             std::move(net));
    }
};

// ── A peer with no printer: the tray must not claim one ──────────────────
void testNoPrinterUnit()
{
    Rig rig;
    rig.fake->deviceList = {
        SpDevice{ 1, "DISK", kSpTypeHardDisk, 0, 65535 },
    };
    assert(!rig.card->hasPrinterUnit());
    std::printf("  a peer with no printer reports none: OK\n");
}

// ── A peer that names a printer by DIB string ────────────────────────────
//
// SpDevice::isPrinter accepts EITHER the "PRINTER" DIB name or the SmartPort
// type byte, because real FujiNet builds have shipped both. Pin both halves:
// getting this wrong makes the paper tray show an unconnected printer while
// the guest happily prints.
void testPrinterDetectedByName()
{
    Rig rig;
    rig.fake->deviceList = {
        SpDevice{ 1, "DISK",    kSpTypeHardDisk, 0, 65535 },
        SpDevice{ 2, "PRINTER", 0,               0, 0     },
    };
    assert(rig.card->hasPrinterUnit());
    std::printf("  printer detected by DIB name: OK\n");
}

void testPrinterDetectedByType()
{
    Rig rig;
    rig.fake->deviceList = {
        SpDevice{ 1, "SOMETHING", kSpTypePrinter, 0, 0 },
    };
    assert(rig.card->hasPrinterUnit());
    std::printf("  printer detected by SmartPort type byte: OK\n");
}

// ── The enumeration is re-read, not cached at attach ─────────────────────
//
// A FujiNet re-enumerates when its config changes, and the card must follow.
// Caching the answer meant plugging a printer into a running FujiNet never
// reached the paper tray.
void testEnumerationIsLive()
{
    Rig rig;
    rig.fake->deviceList = { SpDevice{ 1, "DISK", kSpTypeHardDisk, 0, 65535 } };
    assert(!rig.card->hasPrinterUnit());

    rig.fake->deviceList.push_back(SpDevice{ 2, "PRINTER", kSpTypePrinter, 0, 0 });
    assert(rig.card->hasPrinterUnit());

    std::printf("  device enumeration is re-read, not cached: OK\n");
}

// ── A card with no transport refuses, it does not pretend ────────────────
//
// The null transport is what "no host transport is wired" looks like without
// a null pointer. The distinction that matters is that start() FAILS with a
// message: a silent success would leave the panel showing a running link with
// no peer behind it, which is exactly the state that is hardest to diagnose.
void testNullTransportRefusesToStart()
{
    Rig rig;
    assert(!rig.card->transportLink().isRunning());
    assert(rig.card->transportLink().mode() == FujiNetTransport::Mode::Off);

    std::string err;
    assert(!rig.card->transportLink().start(err));
    assert(!err.empty());

    // And it stays off: a failed start must not leave the card half-armed.
    assert(!rig.card->transportLink().isRunning());
    std::printf("  a card with no transport refuses to start: OK\n");
}

// ── A SmartPort call driven straight at the trap, against the fake ───────
//
// No ROM walk: the stack holds the return address a `JSR` would have pushed
// ($0302, so the inline command is at $0303), and the card is handed the
// magic byte the ROM stores to $C0n2.
struct CallRig : Rig {
    Memory mem;
    std::unique_ptr<M6502> cpu;
    CallRig()
    {
        mem.clearRam();
        mem.resetSoftSwitches();
        cpu = std::make_unique<M6502>(&mem);
        mem.setCpu(cpu.get());
        cpu->hardReset();
        card->setMemory(&mem);
        card->setCpu(cpu.get());
    }
    uint8_t call(uint8_t cmd, const std::vector<uint8_t>& plist)
    {
        mem.memWrite(0x0303, cmd);
        mem.memWrite(0x0304, 0x10); mem.memWrite(0x0305, 0x03);   // list at $0310
        for (std::size_t i = 0; i < plist.size(); ++i)
            mem.memWrite(static_cast<uint16_t>(0x0310 + i), plist[i]);
        cpu->setStackPointer(0xFD);
        mem.memWrite(0x01FE, 0x02); mem.memWrite(0x01FF, 0x03);
        card->deviceSelectWrite(0x02, FujiNetCard::kMagicSmartPort);
        return cpu->getAccumulator();
    }
};

// fujinet-lib's network form reaches the link: STATUS/CONTROL count 4 with
// the unit at cmdList+5, READ/WRITE count 5 ([C] fujinet-lib
// bus/apple2/sp_status_control_dispatch.s, sp_read_nw.s @ 7c2d960).
void testParamCountAndNetworkUnitReachTheLink()
{
    CallRig rig;
    rig.fake->deviceList = { SpDevice{ 1, "NETWORK", kSpTypeNetwork, 0, 0 } };
    assert(rig.call(kSpStatus, {0x04, 0x01, 0x00, 0x40, 0x53, 0x03}) == kSpOk);
    assert(rig.fake->lastOperation == test::FakeFujiNetLink::Operation::Status);
    assert(rig.fake->lastParamCount == 4 && rig.fake->lastNetUnit == 3);
    assert(rig.call(kSpStatus, {0x03, 0x01, 0x00, 0x40, 0x00}) == kSpOk);
    assert(rig.fake->lastParamCount == 3 && rig.fake->lastNetUnit == 0);
    rig.mem.memWrite(0x4000, 0x00); rig.mem.memWrite(0x4001, 0x00);
    assert(rig.call(kSpControl, {0x04, 0x01, 0x00, 0x40, 0x4F, 0x02}) == kSpOk);
    assert(rig.fake->lastParamCount == 4 && rig.fake->lastNetUnit == 2);
    assert(rig.call(kSpRead, {0x05, 0x01, 0x00, 0x40, 0x08, 0x00, 0x02, 0, 0}) == kSpOk);
    assert(rig.fake->lastOperation == test::FakeFujiNetLink::Operation::Read);
    assert(rig.fake->lastParamCount == 5 && rig.fake->lastAddressOrBlock == 2);
    assert(rig.call(kSpWrite, {0x04, 0x01, 0x00, 0x40, 0x01, 0x00, 0, 0, 0}) == kSpOk);
    assert(rig.fake->lastParamCount == 4);
    std::printf("  the guest's count and network unit reach the link: OK\n");
}

// The modem fence keys on the name AND the type, but a $15 named PRINTER is
// HEAD's printer ([D] fujinet-firmware printer.cpp:41 @ 3e27b25).
void testModemFenceByNameAndType()
{
    CallRig rig;
    rig.fake->deviceList = {
        SpDevice{ 1, "MODEM",   kSpTypeModem, 0, 0 },
        SpDevice{ 2, "R:",      kSpTypeModem, 0, 0 },   // a renamed modem
        SpDevice{ 3, "PRINTER", kSpTypeModem, 0, 0 },   // HEAD's printer
    };
    const std::vector<uint8_t> w{0x04, 0x01, 0x00, 0x40, 0x01, 0x00, 0, 0, 0};
    const int before = rig.fake->callCount;
    assert(rig.call(kSpWrite, w) == kSpIoError);
    auto w2 = w; w2[1] = 2;
    assert(rig.call(kSpWrite, w2) == kSpIoError);
    assert(rig.fake->callCount == before && "neither reached the link");
    auto w3 = w; w3[1] = 3;
    assert(rig.call(kSpWrite, w3) == kSpOk && rig.fake->callCount == before + 1);
    rig.card->setAllowLoopback(true);
    assert(rig.call(kSpWrite, w) == kSpOk);
    std::printf("  the modem fence: name or type, not HEAD's $15 printer: OK\n");
}

// While a connected peer is enumerating (no chain yet), nothing that could
// dial out is forwarded; STATUS still is.
void testFenceHoldsWhileTheChainIsUnknown()
{
    CallRig rig;
    rig.fake->connected = true;                 // deviceList empty: enumerating
    const int before = rig.fake->callCount;
    assert(rig.call(kSpOpen, {0x01, 0x05}) == kSpNoDevice);
    assert(rig.call(kSpWrite, {0x04, 0x05, 0x00, 0x40, 0x01, 0x00, 0, 0, 0}) == kSpNoDevice);
    rig.mem.memWrite(0x4000, 0x00); rig.mem.memWrite(0x4001, 0x00);
    assert(rig.call(kSpControl, {0x03, 0x05, 0x00, 0x40, 0x00}) == kSpNoDevice);
    assert(rig.fake->callCount == before);
    assert(rig.call(kSpStatus, {0x03, 0x05, 0x00, 0x40, 0x00}) == kSpOk);
    assert(rig.fake->callCount == before + 1);
    rig.card->setAllowLoopback(true);
    assert(rig.call(kSpOpen, {0x01, 0x05}) == kSpOk);
    std::printf("  no dial-out call is forwarded before the chain is known: OK\n");
}

// No peer when the card looked: the dial-out call is refused HERE with $28.
// It used to go to the link, whose transport check runs later under its own
// lock, so a peer that connected in between got it — the fake answers like
// such a peer would (bug hunt 2026-12-22).
void testFenceHoldsWithNoPeerAtTheCheck()
{
    CallRig rig;
    rig.fake->connected = false;
    const int before = rig.fake->callCount;
    assert(rig.call(kSpWrite, {0x04, 0x05, 0x00, 0x40, 0x01, 0x00, 0, 0, 0}) == kSpNoDevice);
    assert(rig.call(kSpOpen, {0x01, 0x05}) == kSpNoDevice);
    assert(rig.fake->callCount == before && "nothing reached the link");
    // STATUS is still forwarded; with no reply it is the same $28.
    rig.fake->queueResponse({});
    assert(rig.call(kSpStatus, {0x03, 0x05, 0x00, 0x40, 0x00}) == kSpNoDevice);
    std::printf("  no dial-out call is forwarded with no peer at the check: OK\n");
}

// A unit whose DIB STATUS failed during the walk is registered with no name
// and type 0 (SpOverSlipLink::enumerate): it could be the modem, so it is
// fenced as one; with a DIB it is not.
void testUnlabelledUnitIsFenced()
{
    CallRig rig;
    rig.fake->deviceList = { SpDevice{ 10, "", 0, 0, 0 },
                             SpDevice{ 11, "DISK", 0, 0, 0 } };
    const std::vector<uint8_t> w{0x04, 10, 0x00, 0x40, 0x01, 0x00, 0, 0, 0};
    const int before = rig.fake->callCount;
    assert(rig.call(kSpWrite, w) == kSpIoError);
    assert(rig.call(kSpOpen, {0x01, 10}) == kSpIoError);
    assert(rig.fake->callCount == before && "neither reached the link");
    auto w11 = w; w11[1] = 11;
    assert(rig.call(kSpWrite, w11) == kSpOk && rig.fake->callCount == before + 1);
    rig.card->setAllowLoopback(true);
    assert(rig.call(kSpWrite, w) == kSpOk);
    std::printf("  a unit with no DIB is fenced like the modem: OK\n");
}

} // namespace

int main()
{
    std::printf("FujiNet command-surface seam\n");
    testNoPrinterUnit();
    testPrinterDetectedByName();
    testPrinterDetectedByType();
    testEnumerationIsLive();
    testNullTransportRefusesToStart();
    testParamCountAndNetworkUnitReachTheLink();
    testModemFenceByNameAndType();
    testFenceHoldsWhileTheChainIsUnknown();
    testFenceHoldsWithNoPeerAtTheCheck();
    testUnlabelledUnitIsFenced();
    std::printf("OK\n");
    return 0;
}
