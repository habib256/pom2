// POM2 — GPL-3.0-or-later
//
// session_cards — the cards that joined the session format on 2026-11-29:
// the Mouse Card in both models (kinds 22, 23), the Grappler+ (24), the
// Grappler of 1981 (25), the Apple Parallel Interface (26), and the SmartPort
// card running Apple's Liron dump (SmartPort identity 2). With them the
// fresh-install machine — //e Enhanced PAL, Grappler+ / Mockingboard / Mouse /
// SmartPort / Disk II / Le Chat Mauve — saves as it is.
//
// Each card: save -> load into a fresh machine -> save again gives the same
// bytes; the guest then continues on the restored card exactly as on the
// original; and malformed records are refused without touching the machine.
//
// No Apple firmware is needed: a session carries whatever bytes the card was
// given, so a deterministic pattern stands in when roms/ lacks the dump. When
// the dump is there it is used instead (the mice then run the real 68705 mask
// ROM), and nothing is skipped either way.

#include "AppleParallelCard.h"
#include "Block512Backing.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "GrapplerCard.h"
#include "GrapplerClassicCard.h"
#include "LeChatMauveCard.h"
#include "Mockingboard.h"
#include "MouseCard.h"
#include "MouseCardAppleWin.h"
#include "SessionArchive.h"
#include "SessionMachine.h"
#include "SessionSnapshot.h"
#include "SmartPort35Unit.h"
#include "SmartPortCard.h"
#include "SmartPortHdvUnit.h"
#include "SystemProfile.h"
#include "Cffa3000Card.h"
#include "CffaCard.h"
#include "EzColorCard.h"
#include "PrinterCard.h"
#include "SaturnCard.h"
#include "SuperSerialCard.h"
#include "VidHDCard.h"
#include "VidexUltratermCard.h"
#include "VidexVideotermCard.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace pom2;
namespace {
using Blob = std::vector<uint8_t>;
using Card = SessionArchive::Card;

// roms/<name> when the tree has it at the right size, else a pattern.
bool romOr(const char* name, size_t size, uint8_t seed, Blob& out)
{
    for (const char* root : { "", "../", "../../" }) {
        std::ifstream f(std::string(root) + "roms/" + name, std::ios::binary);
        if (!f) continue;
        Blob bytes(size + 1);
        f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        bytes.resize(static_cast<size_t>(f.gcount()));
        if (bytes.size() == size) {
            std::printf("  (roms/%s)\n", name);
            out = std::move(bytes);
            return true;
        }
    }
    out.resize(size);
    for (size_t i = 0; i < size; ++i) out[i] = static_cast<uint8_t>(seed + i * 13 + (i >> 8));
    return false;
}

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

// As the profile switch does after plugging: every card takes the clock.
void settle(EmulationController& c, SystemProfile profile)
{
    c.setVideoStandard(profileConfig(profile).videoStandard);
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
    // ... and the file form decodes to the same records.
    SessionArchive decoded; assert(decodeSessionArchive(bytes, decoded, e));
    Blob again;
    assert(encodeSessionArchive(decoded, again, e));
    assert(again == bytes);
    return bytes;
}

void requireLoad(EmulationController& c, const SessionArchive& s)
{
    std::string e;
    if (!reconstructSession(c, s, e)) { std::fprintf(stderr, "load: %s\n", e.c_str()); assert(false); }
}

// A malformed record is refused, and the machine it was offered to is left
// exactly as it was (and no printer output happened while checking it).
void requireRefused(EmulationController& c, const SessionArchive& s, const char* what)
{
    const Blob before = encode(capture(c));
    const auto epoch = mediaWriteEpoch().load();
    std::string e;
    if (reconstructSession(c, s, e)) { std::fprintf(stderr, "accepted: %s\n", what); assert(false); }
    assert(!e.empty());
    assert(encode(capture(c)) == before);
    assert(mediaWriteEpoch().load() == epoch);
}

void route(EmulationController& c, uint8_t x, uint8_t y, bool button)
{
    auto state = c.lockState();
    (void)c.routeHostMouseLocked(x, y, button);
}

template <typename T> T* at(EmulationController& c, int slot)
{
    auto* card = dynamic_cast<T*>(c.memory().slotBus().peripheral(slot));
    assert(card);
    return card;
}

// ── The MCU's command protocol through the PIA, as the slot firmware drives
//    it (MouseCardAppleWin.h; mouse_card_applewin_smoke_test.cpp). Slot 4.
constexpr uint16_t kMouse = 0xC0C0;
void ddrA(Memory& m, uint8_t ddr) { m.memWrite(kMouse + 1, 0x00); m.memWrite(kMouse, ddr); m.memWrite(kMouse + 1, 0x04); }
void piaOut(Memory& m)
{
    ddrA(m, 0xFF);
    m.memWrite(kMouse + 3, 0x00); m.memWrite(kMouse + 2, 0xFF); m.memWrite(kMouse + 3, 0x04);
}
void send(Memory& m, uint8_t b) { m.memWrite(kMouse, b); m.memWrite(kMouse + 2, 0x30); m.memWrite(kMouse + 2, 0x10); }
// MOUSE_READ ($10): X lo/hi, Y lo/hi, status — what READMOUSE puts in the
// screen holes.
std::array<uint8_t, 5> readMouse(Memory& m)
{
    send(m, 0x10);
    ddrA(m, 0x00);
    std::array<uint8_t, 5> r{};
    r[0] = m.memRead(kMouse);
    for (size_t i = 1; i < r.size(); ++i) {
        m.memWrite(kMouse + 2, 0x00); m.memWrite(kMouse + 2, 0x10);   // read strobe
        r[i] = m.memRead(kMouse);
    }
    m.memWrite(kMouse + 2, 0x00); m.memWrite(kMouse + 2, 0x10);       // ends the reply
    ddrA(m, 0xFF);
    return r;
}
int readX(Memory& m) { const auto r = readMouse(m); return r[0] | (r[1] << 8); }

Blob sessionState(const MouseCardAppleWin& card) { Blob b; card.appendSessionState(b); return b; }

void mouseAppleWin()
{
    std::puts("mouseaw (kind 22)");
    constexpr auto profile = SystemProfile::AppleIIePAL;
    auto source = machine(profile);
    Blob rom; romOr("mouse_341-0270-c.bin", 0x800, 0x41, rom);
    auto owned = std::make_unique<MouseCardAppleWin>(4);
    assert(owned->installRom(rom.data(), rom.size()));
    owned->setVblCycles(312 * 65);             // as SlotCardFactory seats it on PAL
    auto* mouse = owned.get();
    source->memory().slotBus().plug(4, std::move(owned));
    settle(*source, profile);
    Memory& m = source->memory();
    piaOut(m);
    send(m, 0x09);                             // MOUSE_SET: on, VBL interrupt
    send(m, 0x40); send(m, 300 & 0xFF); send(m, 300 >> 8); send(m, 150); send(m, 0);   // POS 300,150
    m.advanceCycles(10);                       // the first tick primes the host trackers
    route(*source, 0, 0, true);                // the host presses, no motion
    m.advanceCycles(5000);                     // ... and the 68705's own 60 Hz timer runs
    assert(mouse->debugSnapshot().bBtn0);
    const SessionArchive saved = capture(*source);
    const auto& rec = saved.slots[4];
    assert(rec.kind == Card::MouseAppleWin);
    assert(rec.identity.size() == 2 + 0x800);
    assert(rec.state.size() == MouseCardAppleWin::kSessionStateBytes);

    // The GUI's counters have run on before the load: no mouse to feed yet.
    auto target = machine(SystemProfile::AppleIIPlus);
    route(*target, 137, 77, false);
    requireLoad(*target, saved);
    auto* restored = at<MouseCardAppleWin>(*target, 4);
    assert(restored->vblCycles() == 312 * 65);
    assert(restored->isReady());
    assert(encode(capture(*target)) == encode(saved));          // same bytes
    assert(restored->debugSnapshot().bBtn0);                    // as saved ...

    // The guest goes on. The host button is up on both sides now: the
    // restored card takes it from the host at its first tick (the button is
    // a physical input), the original from the release routed here.
    route(*source, 0, 0, false);
    bool fired = false;
    for (int i = 0; i < 40; ++i) {
        m.advanceCycles(1000); target->memory().advanceCycles(1000);
        assert(mouse->slotIrqAsserted() == restored->slotIrqAsserted());
        fired |= restored->slotIrqAsserted();
        assert(sessionState(*mouse) == sessionState(*restored));
    }
    assert(fired);                                              // the VBL stamp travelled
    assert(!restored->debugSnapshot().bBtn0);
    const auto a = readMouse(m), b = readMouse(target->memory());
    assert(a == b);
    assert((a[0] | (a[1] << 8)) == 300);
    assert((a[2] | (a[3] << 8)) == 150);

    // The host pointer moves 3 units right: 3 units, not the 137 the
    // restored card's counter would have read from zero.
    route(*target, 140, 77, false);
    target->memory().advanceCycles(10);
    assert(readX(target->memory()) == 303);

    // Refusals.
    auto bad = saved; bad.slots[4].state.pop_back();
    requireRefused(*target, bad, "truncated mouse state");
    bad = saved; bad.slots[4].identity[0] = 2;
    requireRefused(*target, bad, "unknown mouse identity version");
    bad = saved; bad.slots[4].identity.pop_back();
    requireRefused(*target, bad, "truncated mouse EPROM");
    bad = saved; bad.slots[4].state[27] = 0x01;                 // iX past $FFFF
    requireRefused(*target, bad, "mouse position out of range");
    bad = saved; bad.slots[4].state[14] = 9;                    // command cursor
    requireRefused(*target, bad, "mouse command cursor out of range");
    bad = saved; bad.slots[4].state[68] = 2;                    // IRQ level
    requireRefused(*target, bad, "mouse IRQ level not a boolean");
    bad = saved; bad.slots[4].state[60] = 17030 & 0xFF; bad.slots[4].state[61] = 17030 >> 8;
    requireRefused(*target, bad, "NTSC frame on a PAL machine");
    bad = saved; bad.slots[4].state.back() = 0x40;              // stamp >= 2^61
    requireRefused(*target, bad, "VBL stamp out of range");
    // The last kind is the bound: a kind past it cannot even be written.
    bad = saved; bad.slots[4].kind = Card(uint8_t(SessionArchive::kLastCard) + 1);
    Blob bytes; std::string error; assert(!encodeSessionArchive(bad, bytes, error));
}

void mouseMcu()
{
    std::puts("mouse, 68705 LLE (kind 23)");
    constexpr auto profile = SystemProfile::AppleIIe;
    auto source = machine(profile);
    Blob slotRom, mcuRom;
    romOr("mouse_341-0270-c.bin", 0x800, 0x11, slotRom);
    if (!romOr("mouse_341-0269.bin", 0x800, 0x9D, mcuRom)) {
        // A stand-in 68705 program: count in RAM, forever. Reset vector $0100.
        std::fill(mcuRom.begin(), mcuRom.end(), 0x9D);           // NOP
        const uint8_t loop[] = { 0x3C, 0x80, 0x20, 0xFC };       // INC $80 / BRA loop
        std::copy(std::begin(loop), std::end(loop), mcuRom.begin() + 0x100);
        mcuRom[0x7FE] = 0x01; mcuRom[0x7FF] = 0x00;
    }
    auto owned = std::make_unique<MouseCard>(4);
    assert(owned->installRoms(slotRom.data(), slotRom.size(), mcuRom.data(), mcuRom.size()));
    owned->onReset();
    auto* mouse = owned.get();
    source->memory().slotBus().plug(4, std::move(owned));
    settle(*source, profile);
    source->memory().advanceCycles(20000);
    route(*source, 0, 0, true);
    source->memory().advanceCycles(20000);
    const SessionArchive saved = capture(*source);
    assert(saved.slots[4].kind == Card::MouseMcu);
    assert(saved.slots[4].identity.size() == 1 + 0x1000);
    assert(saved.slots[4].state.size() == MouseCard::kSnapshotBytes);

    auto target = machine(SystemProfile::AppleIIPlus);
    route(*target, 90, 40, false);
    requireLoad(*target, saved);
    auto* restored = at<MouseCard>(*target, 4);
    assert(encode(capture(*target)) == encode(saved));
    // Its button is read live off PB7: both hosts have it up from here.
    route(*source, 0, 0, false);
    // MSE1 bytes 9-10 / 13-14 are `lastAxis`: the HOST counter as the MCU
    // last sampled it, a trace nothing reads back. The two hosts' counters
    // differ on purpose here (0 against 90), so those four bytes do too.
    auto blob = [](const MouseCard& c) {
        Blob b; c.appendSnapshotState(b);
        for (size_t i : { 9, 10, 13, 14 }) b[i] = 0;
        return b;
    };
    for (int i = 0; i < 30; ++i) {
        source->memory().advanceCycles(2000); target->memory().advanceCycles(2000);
        assert(blob(*mouse) == blob(*restored));
        assert(mouse->slotIrqAsserted() == restored->slotIrqAsserted());
    }
    // The next host update is a 3-unit move, not 93 from a zero counter.
    route(*target, 93, 40, false);
    Blob input; restored->appendSdkInput(input);                 // ..., acc X (u32 at 5)
    assert(input.size() == 13);
    assert(input[5] == 3);
    assert(input[6] == 0);
    assert(input[9] == 0);

    auto bad = saved; bad.slots[4].state.push_back(0);
    requireRefused(*target, bad, "oversized MSE1 state");
    bad = saved; bad.slots[4].state[4] = 0x01; bad.slots[4].state[5] = 0x08;   // bank $0801
    requireRefused(*target, bad, "EPROM bank out of range");
    bad = saved; bad.slots[4].identity.resize(1 + 0x800);
    requireRefused(*target, bad, "MCU mask ROM missing");
}

void grapplerPlus()
{
    std::puts("grappler (kind 24)");
    constexpr auto profile = SystemProfile::AppleIIe;
    auto source = machine(profile);
    Blob rom; romOr("grappler_plus.bin", GrapplerCard::kRomBytes, 0x33, rom);
    auto owned = std::make_unique<GrapplerCard>(1);
    auto* gp = owned.get();
    assert(gp->installRom(rom));
    gp->setPrinterType(GrapplerCard::PrinterType::Epson);
    gp->setMsbSoftwareControl(false);
    source->memory().slotBus().plug(1, std::move(owned));
    settle(*source, profile);
    Memory& m = source->memory();
    (void)m.memRead(0xC100);                   // into the firmware: $C800 is slot 1's
    m.memWrite(0xC094, 'P' | 0x80);            // a byte (offset & 3 == 0), and A2: IRQ on
    m.memWrite(0xC091, 0);                     // A0: the high $C800 bank
    uint8_t high = 0;
    assert(m.slotBus().getActiveExpansionSlot() == 1);
    assert(gp->slotIrqAsserted());
    assert(gp->peekExpansionRom(0, high));
    assert(high == rom[0x800]);
    assert(gp->spoolBytes() == Blob{'P'});     // S1:1 open: bit 7 dropped

    // A byte the printer has not taken refuses the capture, until it does.
    gp->setOnline(false);
    m.memWrite(0xC090, 'X');
    {
        SessionArchive s; std::string e; auto state = source->lockState();
        assert(!captureSession(s, state.cpu(), state.memory(), source->machineId(), e));
        assert(e.find("slot 1") != std::string::npos);
    }
    gp->setOnline(true);                       // it prints, the ACK comes
    assert(gp->spoolBytes() == (Blob{'P', 'X'}));
    const SessionArchive saved = capture(*source);
    assert(saved.slots[1].kind == Card::GrapplerPlus);
    assert(saved.slots[1].identity.size() == 4 + rom.size());

    auto target = machine(SystemProfile::AppleIIPlus);
    requireLoad(*target, saved);
    auto* restored = at<GrapplerCard>(*target, 1);
    assert(encode(capture(*target)) == encode(saved));
    assert(restored->isRomLoaded());
    assert(!restored->msbSoftwareControl());
    assert(restored->printerType() == GrapplerCard::PrinterType::Epson);
    // The bus side came back: the $C800 owner, the bank, the ACK IRQ.
    assert(target->memory().slotBus().getActiveExpansionSlot() == 1);
    assert(restored->peekExpansionRom(0, high));
    assert(high == rom[0x800]);
    // The bus LINE, not only the card's flip-flop: the card was restored on
    // the candidate machine, then moved to this one, and unplugging released
    // the line (GrapplerCard::updateIrq used to see "no change" and leave it
    // down — the status byte below still read IRQ, no handler would run).
    assert(restored->slotIrqAsserted());
    assert((target->memory().memRead(0xC090) & 0xF1) == 0x81);   // IRQ, Epson DIPs, ACK
    // The paper did not: printed output is the host's, never replayed.
    assert(restored->spoolBytes().empty());
    target->memory().memWrite(0xC090, 'Q' | 0x80);
    assert(restored->spoolBytes() == Blob{'Q'});

    auto bad = saved; bad.slots[1].state[6] = 1;                 // a held byte
    requireRefused(*target, bad, "Grappler+ holding a byte");
    assert(restored->spoolBytes() == Blob{'Q'});
    bad = saved; bad.slots[1].state.pop_back();
    requireRefused(*target, bad, "truncated Grappler+ state");
    bad = saved; bad.slots[1].identity[2] = 8;
    requireRefused(*target, bad, "printer-type DIP out of range");
    bad = saved; bad.slots[1].identity.pop_back();
    requireRefused(*target, bad, "truncated Grappler+ ROM");

    // Without its dump the card runs POM2's stub page and claims no $C800.
    auto stubbed = machine(profile);
    stubbed->memory().slotBus().plug(1, std::make_unique<GrapplerCard>(1));
    settle(*stubbed, profile);
    const SessionArchive stub = capture(*stubbed);
    assert(stub.slots[1].identity.size() == 4);
    requireLoad(*target, stub);
    assert(!at<GrapplerCard>(*target, 1)->isRomLoaded());
    assert(encode(capture(*target)) == encode(stub));
}

void parallelCards()
{
    std::puts("grappler1 + pic (kinds 25, 26)");
    constexpr auto profile = SystemProfile::AppleIIPlus;
    auto source = machine(profile);
    Blob g1Rom, picRom;
    romOr("grappler_eps-1.bin", GrapplerClassicCard::kRomBytes, 0x44, g1Rom);
    romOr("341-0057.bin", AppleParallelCard::kPromBytes, 0x55, picRom);
    auto g1Owned = std::make_unique<GrapplerClassicCard>(1);
    auto picOwned = std::make_unique<AppleParallelCard>(2);
    auto* g1 = g1Owned.get(); auto* pic = picOwned.get();
    assert(g1->loadRom(g1Rom));
    assert(pic->loadProm(picRom));
    source->memory().slotBus().plug(1, std::move(g1Owned));
    source->memory().slotBus().plug(2, std::move(picOwned));
    settle(*source, profile);
    Memory& m = source->memory();
    m.memWrite(0xC091, 'A');                   // Grappler: data latch ...
    m.memWrite(0xC092, 0);                     // ... /STROBE asserted, not released
    m.memWrite(0xC0A0, 'B');                   // PIC: latched (autostrobe off after reset)

    pic->printer().setOnline(false);
    m.memWrite(0xC0A2, 0);                     // a strobe the printer cannot take
    {
        SessionArchive s; std::string e; auto state = source->lockState();
        assert(!captureSession(s, state.cpu(), state.memory(), source->machineId(), e));
        assert(e.find("slot 2") != std::string::npos);
    }
    pic->printer().setOnline(true);            // printed: the cable is quiet again
    const SessionArchive saved = capture(*source);
    assert(saved.slots[1].kind == Card::GrapplerClassic);
    assert(saved.slots[2].kind == Card::AppleParallel);

    auto target = machine(SystemProfile::AppleIIe);
    requireLoad(*target, saved);
    auto* g1r = at<GrapplerClassicCard>(*target, 1);
    auto* picr = at<AppleParallelCard>(*target, 2);
    assert(encode(capture(*target)) == encode(saved));
    assert(g1r->rom() == g1->rom());
    assert(picr->prom() == pic->prom());
    // The guest finishes its strobes on the restored cards: the bytes reach
    // the printer at the far end of this cable.
    target->memory().memWrite(0xC094, 0);      // Grappler: release /STROBE
    target->memory().memWrite(0xC0A2, 0);      // PIC: strobe the latch again
    Blob out;
    (void)g1r->printer().drainSpoolFrom(0, out); assert(out == Blob{'A'});
    out.clear();
    (void)picr->printer().drainSpoolFrom(0, out); assert(out == Blob{'B'});

    auto bad = saved; bad.slots[2].state[9] = 1;
    requireRefused(*target, bad, "PIC holding a byte");
    bad = saved; bad.slots[1].state[7] = 1;
    requireRefused(*target, bad, "Grappler (1981) holding a byte");
    bad = saved; bad.slots[1].identity.pop_back();
    requireRefused(*target, bad, "truncated Grappler (1981) ROM");
    bad = saved; bad.slots[2].identity[1] = 2;
    requireRefused(*target, bad, "PIC SW1:6 not a switch");
}

void smartPortOnLiron()
{
    std::puts("smartport35 on the Liron dump (SmartPort identity 2)");
    constexpr auto profile = SystemProfile::AppleIIe;
    auto source = machine(profile);
    Blob liron; romOr("liron.rom", 4096, 0x66, liron);
    auto owned = std::make_unique<SmartPortCard>(5);
    auto* sp = owned.get();
    assert(sp->installLironRom(liron));
    assert(sp->isLironRomLoaded());
    sp->setUnitCount(2);
    Blob disk(8 * 512);
    for (size_t i = 0; i < disk.size(); ++i) disk[i] = static_cast<uint8_t>(i * 5 + 1);
    auto unit = std::make_unique<SmartPortHdvUnit>();
    assert(unit->blockBacking()->loadFromBytes(disk, "session-liron.hdv", ""));
    sp->setUnit(0, std::move(unit));
    sp->setUnit(1, std::make_unique<SmartPort35Unit>());
    source->memory().slotBus().plug(5, std::move(owned));
    settle(*source, profile);
    // A READ BLOCK the guest has half streamed: unit 1, block 3, 100 bytes.
    sp->deviceSelectWrite(0, 0); sp->deviceSelectWrite(1, 3); sp->deviceSelectWrite(2, 0);
    for (int i = 0; i < 100; ++i) assert(sp->deviceSelectRead(3) == disk[3 * 512 + size_t(i)]);
    const SessionArchive saved = capture(*source);
    const auto& id = saved.slots[5].identity;
    assert(saved.slots[5].kind == Card::SmartPort);
    assert(id.size() == 3 + SmartPortCard::kMaxUnits + 4096);
    assert(id[0] == 2);

    auto target = machine(SystemProfile::AppleIIPlus);
    requireLoad(*target, saved);
    auto* restored = at<SmartPortCard>(*target, 5);
    assert(encode(capture(*target)) == encode(saved));
    assert(restored->isLironRomLoaded());
    assert(restored->lironRom() == liron);
    for (int i = 0; i < 256; ++i) {                 // the page the guest sees
        uint8_t a = 0, b = 0;
        assert(sp->peekSlotRom(uint8_t(i), a));
        assert(restored->peekSlotRom(uint8_t(i), b));
        assert(a == b);
    }
    for (uint16_t i = 0; i < 0x800; ++i) {          // and its $C800 bank
        uint8_t a = 0, b = 0;
        assert(sp->peekExpansionRom(i, a));
        assert(restored->peekExpansionRom(i, b));
        assert(a == b);
    }
    for (int i = 100; i < 512; ++i) {               // the read goes on where it was
        assert(restored->deviceSelectRead(3) == disk[3 * 512 + size_t(i)]);
        (void)sp->deviceSelectRead(3);
    }
    // A fresh READ through the restored card, of another block.
    restored->deviceSelectWrite(0, 0); restored->deviceSelectWrite(1, 6); restored->deviceSelectWrite(2, 0);
    for (int i = 0; i < 512; ++i) assert(restored->deviceSelectRead(3) == disk[6 * 512 + size_t(i)]);

    auto bad = saved; bad.slots[5].identity.pop_back();
    requireRefused(*target, bad, "truncated Liron dump");
    bad = saved; bad.slots[5].identity[2] = 1;      // SuperDrive mode never runs the dump
    requireRefused(*target, bad, "Liron dump in SuperDrive mode");
    bad = saved; bad.slots[5].identity[0] = 3;
    requireRefused(*target, bad, "unknown SmartPort identity");
    assert(!std::filesystem::exists("session-liron.hdv"));
}

// Lot 1 (kinds 27-32, SmartPort identity 3, Serial identity 2): the cards
// whose rewind blob is the whole bus state. Two machines, every card guest-
// driven before the save, then: byte-identical recapture, the original and
// the restored machine run on side by side with the same accesses and stay
// byte-identical, and malformed records are refused untouched.
void lotOneCards()
{
    std::puts("printer, Saturn, Videoterm, E-Z Color, expansion SSC (][+)");
    {
        constexpr auto profile = SystemProfile::AppleIIPlus;
        auto source = machine(profile);
        Memory& m = source->memory();
        Blob fw, normal, sscFw;
        romOr("videx_videoterm_v24_60hz.bin", VidexVideotermCard::kRomBytes, 0x21, fw);
        romOr("videx_videoterm_char_normal.bin", VidexVideotermCard::kCharSetBytes, 0x22, normal);
        romOr("ssc_341-0065-a.bin", SuperSerialCard::kFirmwareBytes, 0x23, sscFw);
        m.slotBus().plug(1, std::make_unique<PrinterCard>(1));
        auto sat = std::make_unique<SaturnCard>(); sat->setMemory(&m);
        m.slotBus().plug(2, std::move(sat));
        auto vt = std::make_unique<VidexVideotermCard>(3);
        assert(vt->loadFirmware(fw));
        assert(vt->loadCharRoms(normal, {}));
        m.slotBus().plug(3, std::move(vt));
        auto ez = std::make_unique<EzColorCard>(); ez->setCpu(&source->cpu());
        ez->setInterruptWiring(EzColorCard::InterruptWiring::Irq);
        m.slotBus().plug(4, std::move(ez));
        auto ssc = std::make_unique<SuperSerialCard>(5);
        assert(ssc->loadFirmware(sscFw));
        m.slotBus().plug(5, std::move(ssc));
        settle(*source, profile);
        // The guest touches each one.
        m.memWrite(0xC090, 'H' | 0x80);                         // printer: a byte
        (void)m.memRead(0xC0A5);                                // Saturn: block 1
        (void)m.memRead(0xC0A3); (void)m.memRead(0xC0A3);       // RAM read + write enable
        m.memWrite(0xD000, 0x5A); m.memWrite(0xE123, 0xA5);
        m.memWrite(0xC0B0, 12); m.memWrite(0xC0B1, 0x12);       // Videoterm R12
        m.memWrite(0xC0B0, 14); m.memWrite(0xC0B1, 0x01);       // R14: the cursor
        m.memWrite(0xC0C1, 0xF4); m.memWrite(0xC0C1, 0x87);     // VDP R7 = $F4
        m.memWrite(0xC0C1, 0x20); m.memWrite(0xC0C1, 0x81);     // R1: interrupts on
        m.memWrite(0xC0DA, 0x0B); m.memWrite(0xC0DB, 0x1E);     // ACIA command, control
        m.advanceCycles(40000);
        const SessionArchive saved = capture(*source);
        const Card kinds[6] = { Card::Empty, Card::Printer, Card::Saturn, Card::Videoterm,
                                Card::EzColor, Card::Serial };
        for (int i = 1; i < 6; ++i) assert(saved.slots[size_t(i)].kind == kinds[i]);
        assert(saved.slots[5].identity[0] == 2);                // the expansion card ...
        assert(saved.slots[5].identity.size() == 9 + SuperSerialCard::kFirmwareBytes);   // ... with its EPROM

        auto target = machine(SystemProfile::AppleIIe);
        requireLoad(*target, saved);
        assert(encode(capture(*target)) == encode(saved));
        Memory& t = target->memory();
        assert(t.memRead(0xD000) == 0x5A);                      // the Saturn's RAM, on the INH line
        assert(t.memRead(0xE123) == 0xA5);
        assert(t.memRead(0xC0DA) == 0x0B);
        assert(at<EzColorCard>(*target, 4)->interruptWiring() == EzColorCard::InterruptWiring::Irq);
        assert(!at<SuperSerialCard>(*target, 5)->builtInPort());
        assert(at<SuperSerialCard>(*target, 5)->firmwareLoaded());
        auto* printer = at<PrinterCard>(*target, 1);
        assert(printer->bytesWritten() == 0);                   // the paper stays the host's
        // Side by side: the same accesses and cycles keep the two identical.
        for (Memory* side : { &m, &t }) {
            side->memWrite(0xC090, 'I' | 0x80);
            side->memWrite(0xD001, 0x77);
            side->memWrite(0xC0B0, 15); side->memWrite(0xC0B1, 0x30);
            side->memWrite(0xC0C0, 0x99);
            side->advanceCycles(60000);
        }
        assert(printer->bytesWritten() == 1);
        assert(encode(capture(*target)) == encode(capture(*source)));

        auto bad = saved; bad.slots[3].identity.pop_back();
        requireRefused(*target, bad, "truncated Videoterm character ROM");
        bad = saved; bad.slots[4].identity[1] = 3;
        requireRefused(*target, bad, "E-Z Color jumper out of range");
        bad = saved; bad.slots[2].state.pop_back();
        requireRefused(*target, bad, "truncated Saturn RAM");
        bad = saved; bad.slots[2].state[5] = 8;
        requireRefused(*target, bad, "Saturn block out of range");
        bad = saved; bad.slots[1].identity.push_back(0);
        requireRefused(*target, bad, "printer card with an identity");
        bad = saved; bad.slots[5].identity[8] = 2;
        requireRefused(*target, bad, "SSC firmware flag not a flag");
    }
    std::puts("CFFA 2.0 rejected translation (][+)");
    {
        constexpr auto profile = SystemProfile::AppleIIPlus;
        auto source = machine(profile);
        auto card = std::make_unique<CffaCard>(7);
        Blob rom(4097, 0xEA);
        rom[0] = 1;
        assert(card->installSessionIdentity(rom));
        assert(card->blockBacking()->loadFromBytes(Blob(8 * 512), "chs", ""));
        source->memory().slotBus().plug(7, std::move(card));
        settle(*source, profile);
        Memory& m = source->memory();
        m.memWrite(0xC0FA, 0);
        m.memWrite(0xC0FF, AtaBlockDevice::kCmdInitParams);
        assert(m.memRead(0xC0F9) == AtaBlockDevice::kErrABRT);
        auto target = machine(profile);
        requireLoad(*target, capture(*source));
        Memory& copy = target->memory();
        copy.memWrite(0xC0FA, 1);
        copy.memWrite(0xC0FE, 0xE0);
        copy.memWrite(0xC0FF, AtaBlockDevice::kCmdRead);
        assert(copy.memRead(0xC0F9) == AtaBlockDevice::kErrIDNF);
        copy.memWrite(0xC0FF, AtaBlockDevice::kCmdInitParams);
        copy.memWrite(0xC0FF, AtaBlockDevice::kCmdRead);
        assert(copy.memRead(0xC0FF) & AtaBlockDevice::kStDRQ);
    }
    std::puts("UltraTerm, VidHD, CFFA3000 (//e)");
    {
        constexpr auto profile = SystemProfile::AppleIIe;
        auto source = machine(profile);
        Memory& m = source->memory();
        Blob fw, chars;
        romOr(VidexUltratermCard::kRomPathEnh + 5, VidexUltratermCard::kRomBytes, 0x31, fw);
        romOr(VidexUltratermCard::kCharPathEnh + 5, VidexUltratermCard::kCharBytes, 0x32, chars);
        auto ut = std::make_unique<VidexUltratermCard>(3);
        assert(ut->loadRoms(fw, chars));
        m.slotBus().plug(3, std::move(ut));
        m.slotBus().plug(5, std::make_unique<VidHDCard>(5));
        auto cffa3 = std::make_unique<Cffa3000Card>(7);
        cffa3->setUnit(2, std::make_unique<SmartPort35Unit>());   // a fixed bay, nothing before it
        m.slotBus().plug(7, std::move(cffa3));
        settle(*source, profile);
        m.memWrite(0xC0B0, 12); m.memWrite(0xC0B1, 0x05);       // UltraTerm CRTC
        m.memWrite(0xC0B2, 0x80);                               // control 1
        m.memWrite(0xC029, 0xC1);                               // VidHD: NEWVIDEO
        m.memWrite(0xC022, 0x3C);                               // and the text colours
        m.advanceCycles(10000);
        const SessionArchive saved = capture(*source);
        assert(saved.slots[3].kind == Card::UltraTerm);
        assert(saved.slots[5].kind == Card::VidHD);
        assert(saved.slots[7].kind == Card::SmartPort);
        assert(saved.slots[7].identity[0] == 3);
        auto target = machine(SystemProfile::AppleIIPlus);
        requireLoad(*target, saved);
        assert(encode(capture(*target)) == encode(saved));
        auto* restored = at<Cffa3000Card>(*target, 7);          // itself, not a SmartPort card
        assert(restored->bayForChainNumber(3) == 2);            // its bays are fixed
        for (Memory* side : { &m, &target->memory() }) {
            side->memWrite(0xC0B0, 13); side->memWrite(0xC0B1, 0x40);
            side->memWrite(0xC022, 0x1F);
            side->advanceCycles(20000);
        }
        assert(encode(capture(*target)) == encode(capture(*source)));
        auto bad = saved; bad.slots[3].identity[0] = 2;
        requireRefused(*target, bad, "unknown UltraTerm identity");
        bad = saved; bad.slots[5].state[4] = 0x7F;
        requireRefused(*target, bad, "VidHD state version");
        // VDHD v3 (2026-12-05) carries $C021 $C02B $C068 $C06E and the
        // Control Panel's phosphor; a v2 record (the four IIgs registers)
        // written before it still loads, the rest at power-on.
        assert(saved.slots[5].state.size() == 14 && saved.slots[5].state[4] == 3);
        auto legacy = saved; legacy.slots[5].state.resize(9); legacy.slots[5].state[4] = 2;
        requireLoad(*target, legacy);
        assert(at<VidHDCard>(*target, 5)->screenColor() == 0x3C &&
               at<VidHDCard>(*target, 5)->pauseMask() == 0x01);
        bad = saved; bad.slots[5].state[12] = 0x00;   // a pause mask without bit 0
        requireRefused(*target, bad, "VidHD pause mask");
        bad = saved; bad.slots[7].identity[2] = 1;
        requireRefused(*target, bad, "CFFA3000 in SuperDrive mode");
    }
}

// The machine a fresh install starts (SlotConfigurationCoordinator.cpp,
// kDefaultCards): it used to refuse at slots 1, 4 and — with the ROM
// download — 5.
void freshInstallMachine()
{
    std::puts("fresh-install //e Enhanced PAL");
    constexpr auto profile = SystemProfile::AppleIIePAL;
    auto source = machine(profile);
    Memory& m = source->memory();
    Blob grappler, mouseRom, liron;
    romOr("grappler_plus.bin", GrapplerCard::kRomBytes, 0x33, grappler);
    romOr("mouse_341-0270-c.bin", 0x800, 0x41, mouseRom);
    romOr("liron.rom", 4096, 0x66, liron);
    auto gp = std::make_unique<GrapplerCard>(1); assert(gp->installRom(grappler));
    m.slotBus().plug(1, std::move(gp));
    auto mb = std::make_unique<MockingboardCard>(2, MockingboardCard::Variant::AC);
    mb->setCpu(&source->cpu());
    m.slotBus().plug(2, std::move(mb));
    auto mouse = std::make_unique<MouseCardAppleWin>(4);
    assert(mouse->installRom(mouseRom.data(), mouseRom.size())); mouse->setVblCycles(312 * 65);
    m.slotBus().plug(4, std::move(mouse));
    auto sp = std::make_unique<SmartPortCard>(5); assert(sp->installLironRom(liron));
    sp->setUnit(0, std::make_unique<SmartPort35Unit>());
    m.slotBus().plug(5, std::move(sp));
    auto disk = std::make_unique<DiskIICard>(6); disk->setCpu(&source->cpu());
    m.slotBus().plug(6, std::move(disk));
    auto rgb = std::make_unique<LeChatMauveCard>(7); rgb->setMemory(&m);
    m.slotBus().plug(7, std::move(rgb));
    settle(*source, profile);
    m.advanceCycles(30000);
    const SessionArchive saved = capture(*source);
    const Card kinds[8] = { Card::Empty, Card::GrapplerPlus, Card::Mockingboard, Card::Empty,
                            Card::MouseAppleWin, Card::SmartPort, Card::DiskII, Card::ChatMauve };
    for (int i = 0; i < 8; ++i) assert(saved.slots[size_t(i)].kind == kinds[i]);
    auto target = machine(SystemProfile::AppleIIPlus);
    requireLoad(*target, saved);
    assert(target->machineId() == snapshotMachineId(profile));
    assert(encode(capture(*target)) == encode(saved));
    // And the same machine loads back over itself (the in-place path).
    requireLoad(*target, saved);
    assert(encode(capture(*target)) == encode(saved));
}
} // namespace

int main()
{
    mouseAppleWin();
    mouseMcu();
    grapplerPlus();
    parallelCards();
    smartPortOnLiron();
    lotOneCards();
    freshInstallMachine();
    std::puts("session_cards: OK");
    return 0;
}
