// POM2 — GPL-3.0-or-later
//
// session_cards_cpu — session kinds 33-41 (SessionCardsCpu.cpp): the cards
// with a processor or a bus protocol of their own. Microsoft SoftCard (33),
// SoftCard II (34), ALS CP/M Card (35), PCPI Applicard (36), Premium SoftCard
// //e in the //e auxiliary slot (37), Apple II Workstation Card (38), the
// Liron card at silicon level (39), DAN ][ (40), CCS 7710 (41).
//
// Each card's processor runs a hand-assembled loop that writes a changing
// value the 6502 side reads (an idle CPU would prove nothing). Then: save ->
// load into a fresh machine of another profile -> save again gives the same
// bytes; the original and the restored machine run on side by side with the
// same accesses and stay byte-identical (the second CPU resumes on the same
// instruction and the same cycle); transfers in flight resume; malformed
// records are refused with the machine untouched.
//
// No firmware is needed: a session carries whatever bytes the card was given,
// so a synthetic ROM stands in (the Liron's dump when roms/ has it — the bus
// responder answers either way), and nothing is skipped.

#include "AlsCpmCard.h"
#include "ApplicardCard.h"
#include "Block512Backing.h"
#include "Ccs7710Card.h"
#include "Dan2Card.h"
#include "Disk35Image.h"
#include "EmulationController.h"
#include "LironCard.h"
#include "MediaWritePolicy.h"
#include "Memory.h"
#include "PremiumSoftCard.h"
#include "SessionArchive.h"
#include "SessionCardsCpu.h"
#include "SessionMedia.h"
#include "SessionMachine.h"
#include "SessionSnapshot.h"
#include "SoftCardIICard.h"
#include "SoftCardZ80.h"
#include "SystemProfile.h"
#include "TestTempPath.h"
#include "WorkstationCard.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace pom2;
namespace {
using Blob = std::vector<uint8_t>;
using Card = SessionArchive::Card;
constexpr double kStockHz = 1022727.0;

// roms/<name> when the tree has it at the right size, else a pattern.
Blob romOr(const char* name, size_t size, uint8_t seed)
{
    for (const char* root : { "", "../", "../../" }) {
        std::ifstream f(std::string(root) + "roms/" + name, std::ios::binary);
        if (!f) continue;
        Blob bytes(size + 1);
        f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        bytes.resize(static_cast<size_t>(f.gcount()));
        if (bytes.size() == size) { std::printf("  (roms/%s)\n", name); return bytes; }
    }
    Blob out(size);
    for (size_t i = 0; i < size; ++i) out[i] = static_cast<uint8_t>(seed + i * 13 + (i >> 8));
    return out;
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
// exactly as it was.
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

template <typename T> T* at(EmulationController& c, int slot)
{
    auto* card = dynamic_cast<T*>(c.memory().slotBus().peripheral(slot));
    assert(card);
    return card;
}

void same(EmulationController& a, EmulationController& b) { assert(encode(capture(a)) == encode(capture(b))); }
// The value the card's processor writes moved while the 6502 watched it.
bool changes(const Blob& seen)
{
    return std::any_of(seen.begin(), seen.end(), [&](uint8_t v) { return v != seen.front(); });
}

void putF64(Blob& b, size_t pos, double v)
{
    uint64_t bits = 0; std::memcpy(&bits, &v, 8);
    for (int k = 0; k < 8; ++k) b[pos + size_t(k)] = uint8_t(bits >> (8 * k));
}
uint32_t u32At(const Blob& b, size_t pos)
{
    return uint32_t(b[pos]) | uint32_t(b[pos + 1]) << 8 | uint32_t(b[pos + 2]) << 16 | uint32_t(b[pos + 3]) << 24;
}

// ── 33: Microsoft SoftCard ───────────────────────────────────────────────
// Z80 at 6502 $1000 (Z80 $0000): 64 times INC the byte at 6502 $0400 and copy
// it to $0401, then write Z80 $E400 = 6502 $C400 — the card's own page — and
// so hand the bus back to the 6502. A grant resumes it at the JR.
//   0000 21 00 F4  LD HL,$F400      0003 06 40     LD B,$40
//   0005 34        INC (HL)         0006 7E        LD A,(HL)
//   0007 32 01 F4  LD ($F401),A     000A 10 F9     DJNZ $0005
//   000C 32 00 E4  LD ($E400),A     000F 18 F2     JR $0003
const uint8_t kSoftCardLoop[] = { 0x21, 0x00, 0xF4, 0x06, 0x40, 0x34, 0x7E, 0x32, 0x01, 0xF4,
                                  0x10, 0xF9, 0x32, 0x00, 0xE4, 0x18, 0xF2 };

// The controller's loop while the Z80 holds the bus, and the 6502's side
// when it hands it back: read what the Z80 wrote, grant the bus again.
Blob softCardRounds(SoftCardZ80& sc, Memory& m, int rounds)
{
    Blob seen;
    for (int i = 0; i < rounds; ++i) {
        if (sc.dmaActive()) { (void)sc.dmaRun(37 + i % 5); continue; }
        seen.push_back(m.memRead(0x0400)); seen.push_back(m.memRead(0x0401));
        m.memWrite(0xC400, 0);
    }
    return seen;
}

void softCard()
{
    std::puts("softcard (kind 33)");
    constexpr auto profile = SystemProfile::AppleIIPlus;
    auto source = machine(profile);
    Memory& m = source->memory();
    auto owned = std::make_unique<SoftCardZ80>();
    owned->setMemory(&m); owned->setCpu(&source->cpu());
    auto* sc = owned.get();
    m.slotBus().plug(4, std::move(owned));
    settle(*source, profile);
    // An accelerated host (2.5x): the carry of a fraction of a CPU cycle
    // between two Z80 instructions is what the session adds to the blob.
    sc->setCpuClock(2.5 * kStockHz); sc->setStandardClock(kStockHz);
    for (size_t i = 0; i < sizeof kSoftCardLoop; ++i) m.memWrite(uint16_t(0x1000 + i), kSoftCardLoop[i]);
    m.memWrite(0xC400, 0);                                    // the first grant: Z80 reset, PC $0000
    assert(sc->dmaActive());
    const Blob first = softCardRounds(*sc, m, 400);
    assert(first.size() >= 4 && first[0] == first[1]);       // 64 INCs and a copy, then the hand-back
    assert(uint8_t(first[2] - first[0]) == 0x40);            // the next pass: 64 more
    for (int i = 0; i < 200 && (!sc->dmaActive() || sc->sessionBusCarry() == 0.0); ++i)
        (void)softCardRounds(*sc, m, 1);
    assert(sc->dmaActive() && sc->sessionBusCarry() != 0.0);  // mid-loop, half a cycle owed
    const SessionArchive saved = capture(*source);
    assert(saved.slots[4].kind == Card::SoftCardZ80);
    assert(saved.slots[4].identity == Blob{1});

    auto target = machine(SystemProfile::AppleIIe);
    requireLoad(*target, saved);
    auto* restored = at<SoftCardZ80>(*target, 4);
    assert(encode(capture(*target)) == encode(saved));
    assert(restored->dmaActive());                            // the Z80 still owns the bus
    assert(restored->sessionBusCarry() == sc->sessionBusCarry());
    restored->setCpuClock(2.5 * kStockHz); restored->setStandardClock(kStockHz);   // the same host
    const Blob a = softCardRounds(*sc, m, 900);
    const Blob b = softCardRounds(*restored, target->memory(), 900);
    assert(a == b && a.size() >= 4);
    same(*source, *target);

    // A //c-class machine has no slot to seat one in.
    std::string e;
    assert(!makeCpuSessionCard(saved.slots[4], 4, SystemProfile::AppleIIc, e) && !e.empty());
    auto bad = saved; bad.slots[4].state[4 + 5 + 18] = 3;      // IM 3
    requireRefused(*target, bad, "SoftCard Z80 in IM 3");
    bad = saved; putF64(bad.slots[4].state, bad.slots[4].state.size() - 8, 1.0);
    requireRefused(*target, bad, "SoftCard bus carry of a whole cycle");
    bad = saved; bad.slots[4].state.pop_back();
    requireRefused(*target, bad, "truncated SoftCard state");
    bad = saved; bad.slots[4].identity = {2};
    requireRefused(*target, bad, "unknown SoftCard identity");
}

// ── 34: SoftCard II ──────────────────────────────────────────────────────
// Boot mode: the 6502 feeds the Z80 its program one byte at a time through
// the latch at $C0C0 (slot 4): LD HL,$8000, then LD (HL),n / INC HL for each
// byte below, then JP $8000. At $8000 (card RAM even in boot mode):
//   8000 D3 00  OUT (0),A (ends boot mode, not delivered)   8002 3C  INC A
//   8003 D3 00  OUT (0),A (to the 6502)   8005 32 00 90  LD ($9000),A
//   8008 18 F8  JR $8002
const uint8_t kSoftCard2Code[] = { 0xD3, 0x00, 0x3C, 0xD3, 0x00, 0x32, 0x00, 0x90, 0x18, 0xF8 };
Blob softCard2Feed()
{
    Blob f = { 0x21, 0x00, 0x80 };
    for (uint8_t b : kSoftCard2Code) { f.push_back(0x36); f.push_back(b); f.push_back(0x23); }
    f.insert(f.end(), { 0xC3, 0x00, 0x80 });
    return f;
}
void feed(Memory& m, const Blob& bytes, size_t from, size_t to)
{
    for (size_t i = from; i < to; ++i) {
        for (int k = 0; k < 64 && (m.memRead(0xC0C1) & 0x01); ++k) m.advanceCycles(7);
        assert(!(m.memRead(0xC0C1) & 0x01));                    // the Z80 took the last one
        m.memWrite(0xC0C0, bytes[i]);
        m.advanceCycles(23);
    }
}
Blob softCard2Rounds(Memory& m, int rounds)
{
    Blob seen;
    for (int i = 0; i < rounds; ++i) {
        m.advanceCycles(11 + i % 7);
        if (m.memRead(0xC0C1) & 0x80) seen.push_back(m.memRead(0xC0C0));
    }
    return seen;
}

void softCard2()
{
    std::puts("softcard2 (kind 34)");
    constexpr auto profile = SystemProfile::AppleIIPlus;
    auto source = machine(profile);
    Memory& m = source->memory();
    auto owned = std::make_unique<SoftCardIICard>();
    auto* s2 = owned.get();
    m.slotBus().plug(4, std::move(owned));
    settle(*source, profile);
    const Blob program = softCard2Feed();
    // Two bytes of LD HL,$8000 fed: the Z80 has taken both and waits for
    // the third — the instruction undone, its bytes in the replay buffer.
    feed(m, program, 0, 2);
    assert(s2->booting());
    const SessionArchive midFeed = capture(*source);
    assert(midFeed.slots[4].kind == Card::SoftCardII);
    auto target = machine(SystemProfile::AppleIIe);
    requireLoad(*target, midFeed);
    assert(encode(capture(*target)) == encode(midFeed));
    Memory& t = target->memory();
    feed(m, program, 2, program.size());
    feed(t, program, 2, program.size());
    const Blob a = softCard2Rounds(m, 300), b = softCard2Rounds(t, 300);
    assert(!s2->booting());
    assert(a == b && a.size() > 8);
    assert(changes(a));
    same(*source, *target);

    // Mid-loop, a fraction of a Z80 instruction owed to the CPU clock.
    m.advanceCycles(13);
    assert(s2->sessionTOwed() < 0.0);
    const SessionArchive saved = capture(*source);
    auto target2 = machine(SystemProfile::AppleIIPlus);
    requireLoad(*target2, saved);
    assert(encode(capture(*target2)) == encode(saved));
    assert(softCard2Rounds(m, 200) == softCard2Rounds(target2->memory(), 200));
    assert(s2->cardRam(0x9000) == at<SoftCardIICard>(*target2, 4)->cardRam(0x9000));
    same(*source, *target2);

    auto bad = saved; putF64(bad.slots[4].state, bad.slots[4].state.size() - 8, 1.0);
    requireRefused(*target2, bad, "SoftCard II owed time ahead of the clock");
    bad = saved; bad.slots[4].state[4 + 7 + 32] = 9;          // replay count past 8
    requireRefused(*target2, bad, "SoftCard II replay buffer");
    bad = saved; bad.slots[4].identity = {1, 0};
    requireRefused(*target2, bad, "SoftCard II identity");
}

// ── 35: ALS CP/M Card ────────────────────────────────────────────────────
// Bank 0 = the Apple. Z80 $0000 = Apple $9000, $7400 = Apple $0400, $E000 =
// card RAM. A loop INCs Apple $0400 and copies it to the card and to $0401,
// interrupts on; the 60 Hz tick (RST 30, IM 0) INCs Apple $0402.
//   0000 31 00 7F  LD SP,$7F00   0003 FB  EI   0004 21 00 74  LD HL,$7400
//   0007 34  INC (HL)   0008 7E  LD A,(HL)   0009 32 00 E0  LD ($E000),A
//   000C 32 01 74  LD ($7401),A   000F 18 F6  JR $0007
//   0030 E5  PUSH HL   0031 21 02 74  LD HL,$7402   0034 34  INC (HL)
//   0035 E1  POP HL   0036 FB  EI   0037 ED 4D  RETI
void alsCpm()
{
    std::puts("alscpm (kind 35)");
    constexpr auto profile = SystemProfile::AppleIIPlus;
    auto source = machine(profile);
    Memory& m = source->memory();
    auto owned = std::make_unique<AlsCpmCard>();
    owned->setMemory(&m); owned->setCpu(&source->cpu());
    auto* als = owned.get();
    m.slotBus().plug(4, std::move(owned));
    settle(*source, profile);
    const uint8_t body[] = { 0x31, 0x00, 0x7F, 0xFB, 0x21, 0x00, 0x74, 0x34, 0x7E, 0x32, 0x00, 0xE0,
                             0x32, 0x01, 0x74, 0x18, 0xF6 };
    const uint8_t tick[] = { 0xE5, 0x21, 0x02, 0x74, 0x34, 0xE1, 0xFB, 0xED, 0x4D };
    for (size_t i = 0; i < sizeof body; ++i) m.memWrite(uint16_t(0x9000 + i), body[i]);
    for (size_t i = 0; i < sizeof tick; ++i) m.memWrite(uint16_t(0x9030 + i), tick[i]);
    m.memWrite(0xC400, 0);                                    // grant: Z80 reset, PC $0000
    auto run = [](AlsCpmCard& card, int cycles) {
        int spent = 0;
        for (int i = 0; spent < cycles && card.dmaActive(); ++i) spent += card.dmaRun(97 + i % 13);
    };
    const uint8_t ticks0 = m.memRead(0x0402);
    run(*als, 45000);                                         // past two ticks
    assert(uint8_t(m.memRead(0x0402) - ticks0) >= 2);
    // One instruction at a time to a point inside an Apple bus cycle (an
    // instruction ending on an Apple write ends on an edge: 0).
    for (int i = 0; i < 64 && als->sessionBusPos() == 0.0; ++i) (void)als->dmaRun(1);
    assert(als->sessionBusPos() != 0.0);
    const SessionArchive saved = capture(*source);
    assert(saved.slots[4].kind == Card::AlsCpm);

    auto target = machine(SystemProfile::AppleIIe);
    requireLoad(*target, saved);
    auto* restored = at<AlsCpmCard>(*target, 4);
    assert(encode(capture(*target)) == encode(saved));       // the 60 Hz deadline survived the load
    const uint8_t ticks = m.memRead(0x0402);
    run(*als, 60000); run(*restored, 60000);
    assert(m.memRead(0x0402) > ticks);
    assert(m.memRead(0x0402) == target->memory().memRead(0x0402));
    assert(als->cardRam(0xE000) == restored->cardRam(0xE000));
    same(*source, *target);

    auto bad = saved; putF64(bad.slots[4].state, bad.slots[4].state.size() - 16, 1.0);
    requireRefused(*target, bad, "ALS bus position of a whole cycle");
    bad = saved; bad.slots[4].state[4 + 5 + 32 + 7] = 0x40;  // tick deadline past 2^62
    requireRefused(*target, bad, "ALS tick deadline");
}

// ── 36: PCPI Applicard ───────────────────────────────────────────────────
// A 2 KB ROM written for the test (the rest a pattern): a counter sent to
// the 6502 and kept in card RAM; the NMI ($C0n7) INCs $9001.
//   0000 31 00 FF  LD SP,$FF00   0003 3C  INC A   0004 D3 00  OUT ($00),A
//   0006 32 00 90  LD ($9000),A   0009 18 F8  JR $0003
//   0066 21 01 90  LD HL,$9001   0069 34  INC (HL)   006A ED 45  RETN
Blob applicardRom()
{
    Blob rom(ApplicardCard::kRomBytes);
    for (size_t i = 0; i < rom.size(); ++i) rom[i] = uint8_t(0x76 ^ (i * 29));
    const uint8_t body[] = { 0x31, 0x00, 0xFF, 0x3C, 0xD3, 0x00, 0x32, 0x00, 0x90, 0x18, 0xF8 };
    const uint8_t nmi[] = { 0x21, 0x01, 0x90, 0x34, 0xED, 0x45 };
    std::copy(std::begin(body), std::end(body), rom.begin());
    std::copy(std::begin(nmi), std::end(nmi), rom.begin() + 0x66);
    return rom;
}
Blob applicardRounds(Memory& m, int rounds)
{
    Blob seen;
    for (int i = 0; i < rounds; ++i) {
        m.advanceCycles(9 + i % 5);
        if (i % 17 == 0) (void)m.memRead(0xC0A7);             // NMI
        if (m.memRead(0xC0A3) & 0x80) seen.push_back(m.memRead(0xC0A0));
    }
    return seen;
}

void applicard()
{
    std::puts("applicard (kind 36)");
    constexpr auto profile = SystemProfile::AppleIIe;
    auto source = machine(profile);
    Memory& m = source->memory();
    auto owned = std::make_unique<ApplicardCard>();
    assert(owned->loadRom(applicardRom()));
    m.slotBus().plug(2, std::move(owned));
    settle(*source, profile);
    const Blob warm = applicardRounds(m, 120);
    assert(warm.size() > 8 && changes(warm));
    m.advanceCycles(7);
    const SessionArchive saved = capture(*source);
    assert(saved.slots[2].kind == Card::Applicard);
    assert(saved.slots[2].identity.size() == 1 + ApplicardCard::kRomBytes);

    auto target = machine(SystemProfile::AppleIIPlus);
    requireLoad(*target, saved);
    assert(at<ApplicardCard>(*target, 2)->rom() == at<ApplicardCard>(*source, 2)->rom());
    assert(encode(capture(*target)) == encode(saved));
    assert(applicardRounds(m, 300) == applicardRounds(target->memory(), 300));
    same(*source, *target);

    auto bad = saved; bad.slots[2].identity.pop_back();
    requireRefused(*target, bad, "truncated Applicard ROM");
    bad = saved; putF64(bad.slots[2].state, bad.slots[2].state.size() - 8, 0.5);
    requireRefused(*target, bad, "Applicard owed time ahead of the clock");
    bad = saved; bad.slots[2].state[4 + 7 + 21] = 3;          // a prefix that is no prefix
    requireRefused(*target, bad, "Applicard Z80 prefix");
}

// ── 37: Premium SoftCard //e, the //e auxiliary slot ─────────────────────
// Its Z80's memory IS the aux RAM: the program sits at aux $0000 and writes
// a counter at aux $9000, which the 6502 reads with RAMRD on.
//   0000 3C  INC A   0001 32 00 90  LD ($9000),A   0004 18 FA  JR $0000
uint8_t readAux(Memory& m, uint16_t a)
{
    m.memWrite(0xC003, 0); const uint8_t v = m.memRead(a); m.memWrite(0xC002, 0);
    return v;
}
Blob premiumRounds(Memory& m, int rounds)
{
    Blob seen;
    for (int i = 0; i < rounds; ++i) { m.advanceCycles(5 + i % 9); seen.push_back(readAux(m, 0x9000)); }
    return seen;
}

void premiumSoftCard()
{
    std::puts("premium softcard //e (kind 37, the aux slot)");
    constexpr auto profile = SystemProfile::AppleIIe;
    auto source = machine(profile);
    Memory& m = source->memory();
    auto owned = std::make_unique<PremiumSoftCard>();
    owned->setMemory(&m);
    auto* psc = owned.get();
    m.slotBus().plug(PremiumSoftCard::kAuxSlot, std::move(owned));
    settle(*source, profile);
    const uint8_t code[] = { 0x3C, 0x32, 0x00, 0x90, 0x18, 0xFA };
    for (size_t i = 0; i < sizeof code; ++i) m.auxPhysical(uint16_t(i)) = code[i];
    m.memWrite(0xC07E, 0x00);                                 // held in reset
    m.memWrite(0xC07E, 0x41);                                 // out of reset, run
    assert(psc->z80Running());
    const Blob warm = premiumRounds(m, 40);
    assert(changes(warm));
    m.advanceCycles(3);
    assert(psc->sessionTOwed() < 0.0);
    const SessionArchive saved = capture(*source);
    assert(saved.slots[0].kind == Card::PremiumSoftCard);
    assert(saved.slots[0].identity == Blob{1});
    for (int i = 1; i <= 7; ++i) assert(saved.slots[size_t(i)].kind == Card::Empty);

    auto target = machine(SystemProfile::AppleIIPlus);
    requireLoad(*target, saved);
    auto* restored = at<PremiumSoftCard>(*target, PremiumSoftCard::kAuxSlot);
    assert(target->memory().auxSlotPort() == restored);      // seated on THIS machine's aux RAM
    assert(target->memory().auxPhysical(0) == 0x3C);          // the Z80's memory came in the core
    assert(encode(capture(*target)) == encode(saved));
    assert(premiumRounds(m, 200) == premiumRounds(target->memory(), 200));
    same(*source, *target);
    requireLoad(*target, saved);                              // the in-place path
    assert(encode(capture(*target)) == encode(saved));

    // Only a slotted //e takes it, and only in the aux slot.
    std::string e;
    assert(!makeAuxSlotSessionCard(saved.slots[0], SystemProfile::AppleIIPlus, e) && !e.empty());
    e.clear();
    assert(!makeCpuSessionCard(saved.slots[0], 3, SystemProfile::AppleIIe, e) && !e.empty());
    SessionArchive::Slot record; e.clear();
    assert(!captureAuxSlotSessionCard(restored, false, record, e) && !e.empty());
    auto bad = saved; putF64(bad.slots[0].state, bad.slots[0].state.size() - 8, 2.0);
    requireRefused(*target, bad, "Premium SoftCard owed time ahead of the clock");
    bad = saved; bad.slots[0].identity = {2};
    requireRefused(*target, bad, "Premium SoftCard identity");
    bad = saved; bad.slots[3] = bad.slots[0]; bad.slots[0] = {};
    requireRefused(*target, bad, "Premium SoftCard in slot 3");
}

// ── 38: Apple II Workstation Card ────────────────────────────────────────
// A 64 KiB image written for the test (a pattern around a program): its
// 65C02 INCs card $0200 — the host's $Cn00 — and copies it to $0201; the
// interval timer's IRQ acknowledges at $7B00 and INCs $0202.
//   C000 A2 FF 9A  LDX #$FF / TXS   C003 A9 00 8D 00 7B  LDA #0 / STA $7B00
//   C008 58  CLI   C009 EE 00 02  INC $0200   C00C AD 00 02  LDA $0200
//   C00F 8D 01 02  STA $0201   C012 4C 09 C0  JMP $C009
//   C100 48  PHA   C101 A9 01 8D 00 7B  LDA #1 / STA $7B00
//   C106 EE 02 02  INC $0202   C109 68  PLA   C10A 40  RTI
Blob workstationRom()
{
    Blob rom(WorkstationCard::kRomBytes);
    for (size_t i = 0; i < rom.size(); ++i) rom[i] = uint8_t(0x5A ^ (i * 7) ^ (i >> 9));
    const uint8_t body[] = { 0xA2, 0xFF, 0x9A, 0xA9, 0x00, 0x8D, 0x00, 0x7B, 0x58, 0xEE, 0x00, 0x02,
                             0xAD, 0x00, 0x02, 0x8D, 0x01, 0x02, 0x4C, 0x09, 0xC0 };
    const uint8_t irq[] = { 0x48, 0xA9, 0x01, 0x8D, 0x00, 0x7B, 0xEE, 0x02, 0x02, 0x68, 0x40 };
    std::copy(std::begin(body), std::end(body), rom.begin() + 0xC000);
    std::copy(std::begin(irq), std::end(irq), rom.begin() + 0xC100);
    rom[0xFFFA] = 0x00; rom[0xFFFB] = 0xC1;
    rom[0xFFFC] = 0x00; rom[0xFFFD] = 0xC0;
    rom[0xFFFE] = 0x00; rom[0xFFFF] = 0xC1;
    return rom;
}
Blob workstationRounds(Memory& m, int rounds)
{
    Blob seen;
    for (int i = 0; i < rounds; ++i) {
        m.advanceCycles(31 + i % 11);
        seen.push_back(m.memRead(0xC101)); seen.push_back(m.memRead(0xC102));
    }
    return seen;
}

void workstation()
{
    std::puts("workstation (kind 38)");
    constexpr auto profile = SystemProfile::AppleIIe;
    auto source = machine(profile);
    Memory& m = source->memory();
    auto owned = std::make_unique<WorkstationCard>(1);
    assert(owned->installRom(workstationRom()));
    auto* ws = owned.get();
    m.slotBus().plug(1, std::move(owned));
    settle(*source, profile);
    const Blob warm = workstationRounds(m, 200);
    assert(ws->cardRam(0x0202) > 0);                          // the timer IRQ ran
    assert(m.memRead(0xC100) == ws->cardRam(0x0200));        // the host's window on its RAM
    for (int i = 0; i < 200 && ws->sessionPacing().cpuDebt == 0; ++i) m.advanceCycles(5);
    assert(ws->sessionPacing().cpuDebt != 0);                // mid-instruction against the slice
    const SessionArchive saved = capture(*source);
    assert(saved.slots[1].kind == Card::Workstation);
    assert(saved.slots[1].identity == Blob{1});              // the dump is in the state

    auto target = machine(SystemProfile::AppleIIPlus);
    requireLoad(*target, saved);
    auto* restored = at<WorkstationCard>(*target, 1);
    assert(restored->rom() == ws->rom());
    assert(encode(capture(*target)) == encode(saved));
    assert(workstationRounds(m, 400) == workstationRounds(target->memory(), 400));
    assert(restored->cardPc() == ws->cardPc());
    same(*source, *target);

    // Its CPU right after a CLI, SEI or PLP: the decision already made travels
    // (WSKPOLL), in a section older readers skip; none is written otherwise.
    {
        Blob section; bool found = true; std::string error;
        assert(findSessionCoreSection(saved.core, "WSKPOLL", 4096, section, found, error) && !found);
        for (const uint8_t decision : {uint8_t{1}, uint8_t{2}, uint8_t{4}}) {
            assert(ws->setInterruptDecision(decision));
            const auto decided = capture(*source);
            assert(findSessionCoreSection(decided.core, "WSKPOLL", 4096, section, found, error) && found);
            assert((section == Blob{1, 1, 1, decision}));
            requireLoad(*target, decided);
            assert(at<WorkstationCard>(*target, 1)->interruptDecision() == decision);
            auto rebuilt = machine(SystemProfile::AppleIIPlus);
            requireLoad(*rebuilt, decided);
            assert(at<WorkstationCard>(*rebuilt, 1)->interruptDecision() == decision);
            assert(encode(capture(*rebuilt)) == encode(decided));
        }
        ws->setInterruptDecision(0);
        requireLoad(*target, saved);
        assert(at<WorkstationCard>(*target, 1)->interruptDecision() == 0);
        for (const Blob& wrong : {Blob{1, 1, 1, 3}, Blob{1, 1, 1, 0}, Blob{1, 1, 2, 1}, Blob{1, 2, 1, 1}, Blob{1, 0}, Blob{}}) {
            auto forged = saved;
            appendSessionCoreSection(forged.core, "WSKPOLL", wrong);
            requireRefused(*target, forged, "malformed WSKPOLL");
        }
    }

    auto bad = saved;                                         // the ROM blob one byte short
    bad.slots[1].state.erase(bad.slots[1].state.begin() + 4);
    bad.slots[1].state[0] = 0xFF; bad.slots[1].state[1] = 0xFF; bad.slots[1].state[2] = 0x00; bad.slots[1].state[3] = 0x00;
    requireRefused(*target, bad, "truncated Workstation ROM");
    bad = saved; bad.slots[1].state[4 + WorkstationCard::kRomBytes + 4 + 4] = 3;   // WSK1 version 3
    requireRefused(*target, bad, "Workstation blob version");
    bad = saved;
    {
        const size_t debt = bad.slots[1].state.size() - 20;
        bad.slots[1].state[debt] = 65;
    }
    requireRefused(*target, bad, "Workstation CPU debt");
}

// ── 39: the Liron card at silicon level ──────────────────────────────────
// Its bus responder, driven through the card's IWM registers as the EPROM
// drives them: PH1 + PH3 address the bus, PH0 is REQ, Q6 + Q7 write a byte.
// The frame encoder is smartport_bus_device_test's.
Blob frame(uint8_t dest, uint8_t type, const Blob& body)
{
    Blob w = { 0xFF, 0xFF, 0xC3 };
    const uint8_t odd = static_cast<uint8_t>(body.size() % 7);
    const uint8_t grp = static_cast<uint8_t>(body.size() / 7);
    const uint8_t hdr[7] = { dest, 0x00, type, 0x00, 0x00, odd, grp };
    uint8_t sum = 0;
    for (uint8_t h : hdr) { w.push_back(h | 0x80); sum ^= (h | 0x80); }
    auto section = [&](const uint8_t* p, int n) {
        uint8_t high = 0x80;
        for (int k = 0; k < n; ++k) if (p[k] & 0x80) high |= 0x40 >> k;
        w.push_back(high);
        for (int k = 0; k < n; ++k) { w.push_back(p[k] | 0x80); sum ^= p[k]; }
    };
    if (odd) section(body.data(), odd);
    for (int g = 0; g < grp; ++g) section(body.data() + odd + g * 7, 7);
    w.push_back(sum | 0xAA);
    w.push_back((sum >> 1) | 0xAA);
    w.push_back(0xC8);
    return w;
}
uint8_t replyStatus(const Blob& r)
{
    size_t i = 0; while (i < r.size() && r[i] != 0xC3) ++i;
    assert(i + 7 < r.size());
    return static_cast<uint8_t>(r[i + 5] & 0x7F);
}
Blob replyBody(const Blob& r)
{
    size_t i = 0; while (i < r.size() && r[i] != 0xC3) ++i;
    assert(i + 8 < r.size());
    const uint8_t odd = static_cast<uint8_t>(r[i + 6] & 0x7F);
    const uint8_t grp = static_cast<uint8_t>(r[i + 7] & 0x7F);
    size_t p = i + 8;
    Blob body;
    auto section = [&](int n) {
        const uint8_t high = r[p++];
        for (int k = 0; k < n; ++k) {
            uint8_t v = static_cast<uint8_t>(r[p++] & 0x7F);
            if (high & static_cast<uint8_t>(0x40 >> k)) v |= 0x80;
            body.push_back(v);
        }
    };
    if (odd) section(odd);
    for (int g = 0; g < grp; ++g) section(7);
    return body;
}
void lironSend(LironCard& c, const Blob& wire)
{
    c.deviceSelectWrite(0x1, 0);                              // PH0 up: REQ
    c.deviceSelectWrite(0xD, 0);                              // Q6
    for (uint8_t b : wire) c.deviceSelectWrite(0xF, b);       // Q7 + the byte
    c.deviceSelectWrite(0xF, 0x00);                           // the drained handshake
    c.deviceSelectWrite(0x0, 0);                              // REQ down: ACK
    c.deviceSelectWrite(0xE, 0);                              // Q7 off
    c.deviceSelectWrite(0xC, 0);                              // Q6 off
}
Blob lironRead(LironCard& c, size_t most)
{
    Blob out;
    while (out.size() < most) {
        const uint8_t v = c.deviceSelectRead(0xC);
        if (!(v & 0x80)) break;
        out.push_back(v);
    }
    return out;
}
Blob lironTransact(LironCard& c, const Blob& wire)
{
    lironSend(c, wire);
    c.deviceSelectWrite(0x1, 0);                              // REQ up: the reply
    Blob reply = lironRead(c, 4096);
    c.deviceSelectWrite(0x0, 0);
    return reply;
}
Blob blockOf(const Disk35Image& img, uint32_t b) { Blob out(512); assert(img.readBlock(b, out.data())); return out; }
Blob blockOf(const Block512Backing& blk, uint32_t b) { Blob out(512); assert(blk.readBlock(b, out.data())); return out; }

void liron()
{
    std::puts("liron (kind 39)");
    constexpr auto profile = SystemProfile::AppleIIe;
    const std::string floppy = pom2test::tempPath("pom2-session-liron-35.po");
    const std::string hdv = pom2test::tempPath("pom2-session-liron.hdv");
    Blob h(128 * 512);
    {
        Blob a(409600);
        for (size_t i = 0; i < a.size(); ++i) a[i] = uint8_t(i * 3 + (i >> 9));
        for (size_t i = 0; i < h.size(); ++i) h[i] = uint8_t(i * 11 + (i >> 9) + 1);
        std::ofstream(floppy, std::ios::binary).write(reinterpret_cast<const char*>(a.data()), std::streamsize(a.size()));
        std::ofstream(hdv, std::ios::binary).write(reinterpret_cast<const char*>(h.data()), std::streamsize(h.size()));
    }
    auto source = machine(profile);
    Memory& m = source->memory();
    auto owned = std::make_unique<LironCard>(5);
    assert(owned->installRom(romOr("liron.rom", 4096, 0x66)));
    owned->setUnitCount(2);
    std::string err;
    assert(owned->mountBay(0, floppy, err));
    assert(owned->mountBay(1, hdv, err));
    // Neither the process default (ctest runs with POM2_MEDIA_WRITE_DEFAULT=
    // protected) nor the opposite decides anything here: unit 1 (the 3.5")
    // is writable, unit 2 (the hard disk) is PROTECTED by its notch, and the
    // kind each bay does not hold keeps an opt-in AGAINST the default —
    // the empty 3.5" behind Sony mechanism 1 sets that mechanism's
    // write-protect sense, which the runtime carries. Left to the default,
    // that bay's session refused to load (found under ctest's default).
    owned->setBayWriteBack(0, true);
    owned->setBayWriteBack(1, false);
    owned->setBayHostWriteProtected(1, true);
    owned->sessionBlocks(0).setWriteBackEnabled(!pom2::mediaWritableByDefault());
    owned->sessionImage(1).setWriteBackEnabled(!pom2::mediaWritableByDefault());
    auto* lr = owned.get();
    m.slotBus().plug(5, std::move(owned));
    settle(*source, profile);
    lr->onReset();
    assert(lr->sessionImage(0).isLoaded() && lr->sessionBlocks(1).isLoaded());
    lr->deviceSelectWrite(0x9, 0);                            // the drive enable
    lr->deviceSelectWrite(0x3, 0);                            // PH1 and PH3: the bus
    lr->deviceSelectWrite(0x7, 0);
    assert(replyStatus(lironTransact(*lr, frame(1, 0x00, { 0x05, 0x02 }))) == 0x00);   // INIT
    (void)lironTransact(*lr, frame(2, 0x00, { 0x05, 0x02 }));
    m.advanceCycles(300);

    // A disk the guest ejected and the host has not taken out: refused.
    lr->requestGuestEject(0, lr->bayMediaIdentity(0));
    {
        SessionArchive s; std::string e; auto state = source->lockState();
        assert(!captureSession(s, state.cpu(), state.memory(), source->machineId(), e));
        assert(e.find("Liron") != std::string::npos);
    }
    lr->cancelGuestEject(0);

    // A WRITE to unit 1 (the 3.5") whose data packet has not come yet.
    lironSend(*lr, frame(1, 0x00, { 0x02, 0x03, 0x00, 0x08, 0x05, 0x00, 0x00, 0x00, 0x00 }));
    lr->deviceSelectWrite(0x1, 0); lr->deviceSelectWrite(0x0, 0);
    const SessionArchive pending = capture(*source);
    assert(pending.slots[5].kind == Card::Liron);
    assert(pending.slots[5].identity.size() == 3 + 4096 && pending.slots[5].identity[1] == 2);

    auto target = machine(SystemProfile::AppleIIPlus);
    requireLoad(*target, pending);
    auto* restored = at<LironCard>(*target, 5);
    assert(encode(capture(*target)) == encode(pending));
    assert(restored->sessionImage(0).isSessionMedia());      // a detached copy, no host file
    Blob data(512);
    for (size_t i = 0; i < data.size(); ++i) data[i] = uint8_t(0xC0 ^ i);
    // The data packet lands on the session's copy of the same disk: the
    // pending WRITE's medium was carried as its bay, not as a mount id.
    for (LironCard* c : { lr, restored }) {
        assert(replyStatus(lironTransact(*c, frame(1, 0x02, data))) == 0x00);
        assert(blockOf(c->sessionImage(0), 5) == data);
    }
    m.advanceCycles(500); target->memory().advanceCycles(500);
    same(*source, *target);

    // A WRITE to unit 2, the protected hard disk, saved before its data
    // packet: on both sides it is answered $2B (write-protected) and the
    // block stays as it was.
    lironSend(*lr, frame(2, 0x00, { 0x02, 0x03, 0x00, 0x08, 0x04, 0x00, 0x00, 0x00, 0x00 }));
    lr->deviceSelectWrite(0x1, 0); lr->deviceSelectWrite(0x0, 0);
    const SessionArchive protectedWrite = capture(*source);
    auto target3 = machine(SystemProfile::AppleIIPlus);
    requireLoad(*target3, protectedWrite);
    auto* restored3 = at<LironCard>(*target3, 5);
    assert(encode(capture(*target3)) == encode(protectedWrite));
    assert(restored3->busUnitWriteProtected(1) && !restored3->busUnitWriteProtected(0));
    assert(restored3->sessionImage(1).isWriteBackEnabled() == !pom2::mediaWritableByDefault());
    const Blob block4(h.begin() + 4 * 512, h.begin() + 5 * 512);
    for (LironCard* c : { lr, restored3 }) {
        assert(replyStatus(lironTransact(*c, frame(2, 0x02, data))) == 0x2B);
        assert(blockOf(c->sessionBlocks(1), 4) == block4);
    }
    same(*source, *target3);

    // A READ of unit 2 (the hard disk), its reply half taken.
    lironSend(*lr, frame(2, 0x00, { 0x01, 0x03, 0x00, 0x08, 0x03, 0x00, 0x00, 0x00, 0x00 }));
    lr->deviceSelectWrite(0x1, 0);
    const Blob head = lironRead(*lr, 100);
    assert(head.size() == 100);
    const SessionArchive midRead = capture(*source);
    auto target2 = machine(SystemProfile::AppleIIe);
    requireLoad(*target2, midRead);
    auto* restored2 = at<LironCard>(*target2, 5);
    assert(encode(capture(*target2)) == encode(midRead));
    Blob tailA = lironRead(*lr, 4096), tailB = lironRead(*restored2, 4096);
    lr->deviceSelectWrite(0x0, 0); restored2->deviceSelectWrite(0x0, 0);
    assert(tailA == tailB && !tailA.empty());
    Blob whole = head; whole.insert(whole.end(), tailA.begin(), tailA.end());
    assert(replyStatus(whole) == 0x00);
    assert(replyBody(whole) == blockOf(lr->sessionBlocks(1), 3));
    same(*source, *target2);

    auto bad = midRead;
    const uint32_t partLen = u32At(bad.slots[5].state, 0);
    bad.slots[5].state[4 + partLen - 28] = 2;                 // bay 0's 3.5" decoded as a hard disk
    requireRefused(*target2, bad, "Liron bay tag");
    bad = midRead;
    bad.slots[5].state[4 + partLen - 14] |= 1;                // an "empty 3.5"" opt-in on a loaded one
    requireRefused(*target2, bad, "Liron opt-in on a loaded medium");
    bad = midRead;
    const uint32_t runtimeLen = u32At(bad.slots[5].state, 4);
    bad.slots[5].state[8 + runtimeLen + 1] = 0x80;            // UniDisk mask bit 15
    requireRefused(*target2, bad, "Liron UniDisk mask");
    bad = midRead; bad.slots[5].identity[1] = 3;
    requireRefused(*target2, bad, "Liron odd unit count");
    bad = midRead; bad.slots[5].identity.pop_back();
    requireRefused(*target2, bad, "truncated Liron dump");
    source.reset(); target.reset(); target2.reset(); target3.reset();
    std::filesystem::remove(floppy); std::filesystem::remove(hdv);
}

// ── 40: DAN ][ Controller ────────────────────────────────────────────────
// The 8255 in slot 7 ($C0F0 data, $C0F2 status, $C0F3 control): $AC, then
// command, unit, buffer, block; the status, then 512 bytes either way.
void danCommand(Memory& m, uint8_t cmd, uint8_t unit, uint16_t block)
{
    m.memWrite(0xC0F3, 0xFA);
    for (uint8_t b : { uint8_t(0xAC), cmd, unit, uint8_t(0x00), uint8_t(0x08), uint8_t(block), uint8_t(block >> 8) })
        m.memWrite(0xC0F0, b);
}
Blob danRead(Memory& m, size_t n)
{
    Blob out;
    for (size_t i = 0; i < n; ++i) { assert(m.memRead(0xC0F2) & 0x20); out.push_back(m.memRead(0xC0F0)); }
    return out;
}

void dan2()
{
    std::puts("dan2 (kind 40)");
    constexpr auto profile = SystemProfile::AppleIIe;
    auto source = machine(profile);
    Memory& m = source->memory();
    auto owned = std::make_unique<Dan2Card>(7);
    Blob sdA(64 * 512), sdB(64 * 512);
    for (size_t i = 0; i < sdA.size(); ++i) { sdA[i] = uint8_t(i * 5 + 3); sdB[i] = uint8_t(i * 9 + (i >> 9)); }
    assert(owned->backing(0).loadFromBytes(sdA, "session-dan2-a.po", ""));
    assert(owned->backing(1).loadFromBytes(sdB, "session-dan2-b.po", ""));
    // Labels, not files: nothing may ever be written back under these names.
    owned->backing(0).setWriteBackEnabled(false);
    owned->backing(1).setWriteBackEnabled(false);
    auto* dan = owned.get();
    m.slotBus().plug(7, std::move(owned));
    settle(*source, profile);
    // A READ of block 3 on SD A, its 512 bytes 100 in.
    danCommand(m, 1, 0x70, 3);
    assert(danRead(m, 1) == Blob{0x00});
    const Blob head = danRead(m, 100);
    const SessionArchive midRead = capture(*source);
    assert(midRead.slots[7].kind == Card::Dan2);
    auto target = machine(SystemProfile::AppleIIPlus);
    requireLoad(*target, midRead);
    auto* restored = at<Dan2Card>(*target, 7);
    assert(encode(capture(*target)) == encode(midRead));
    Memory& t = target->memory();
    const Blob tailA = danRead(m, 412), tailB = danRead(t, 412);
    assert(tailA == tailB);
    Blob whole = head; whole.insert(whole.end(), tailA.begin(), tailA.end());
    assert(whole == Blob(sdA.begin() + 3 * 512, sdA.begin() + 4 * 512));
    same(*source, *target);

    // A WRITE of block 2 on SD B, 100 bytes in, on both.
    Blob data(512);
    for (size_t i = 0; i < data.size(); ++i) data[i] = uint8_t(0x3C ^ i);
    for (Memory* side : { &m, &t }) {
        danCommand(*side, 2, 0xF0, 2);
        assert(danRead(*side, 1) == Blob{0x00});
        for (size_t i = 0; i < 100; ++i) side->memWrite(0xC0F0, data[i]);
    }
    assert(restored->transferInFlight(1) == 100 && restored->transferInFlight(0) == 0);
    const SessionArchive midWrite = capture(*source);
    auto target2 = machine(SystemProfile::AppleIIPlus);
    requireLoad(*target2, midWrite);
    for (Memory* side : { &m, &target2->memory() })
        for (size_t i = 100; i < 512; ++i) side->memWrite(0xC0F0, data[i]);
    assert(blockOf(dan->backing(1), 2) == data);
    assert(blockOf(at<Dan2Card>(*target2, 7)->backing(1), 2) == data);
    same(*source, *target2);

    // The disk under that WRITE swapped (mountSessionDrive): the rest of the
    // block goes nowhere, the old block stays, the card takes commands again.
    restored->failInterruptedTransfer(1, 100);
    for (size_t i = 100; i < 512; ++i) t.memWrite(0xC0F0, data[i]);
    assert(blockOf(restored->backing(1), 2) == Blob(sdB.begin() + 2 * 512, sdB.begin() + 3 * 512));
    assert(restored->transferInFlight(1) == 0);
    danCommand(t, 0, 0xF0, 0);                                // STATUS
    assert(danRead(t, 1) == Blob{0x00});

    // SD A protected by its notch, set explicitly (never the process
    // default): a WRITE is answered $2B on both sides, the block stays, and
    // a session of the protected card loads back protected.
    dan->backing(0).setHostWriteProtected(true);
    at<Dan2Card>(*target2, 7)->backing(0).setHostWriteProtected(true);
    for (Memory* side : { &m, &target2->memory() }) {
        danCommand(*side, 2, 0x70, 1);
        assert(danRead(*side, 1) == Blob{0x2B});
    }
    assert(blockOf(dan->backing(0), 1) == Blob(sdA.begin() + 512, sdA.begin() + 2 * 512));
    same(*source, *target2);
    const SessionArchive notched = capture(*source);
    auto target3 = machine(SystemProfile::AppleIIe);
    requireLoad(*target3, notched);
    assert(encode(capture(*target3)) == encode(notched));
    assert(at<Dan2Card>(*target3, 7)->backing(0).isWriteProtected());
    assert(!at<Dan2Card>(*target3, 7)->backing(1).isWriteProtected());

    auto bad = midWrite; bad.slots[7].state[4 + 13] = 5;     // write unit past the discard marker
    requireRefused(*target2, bad, "DAN ][ write unit");
    bad = midWrite; bad.slots[7].identity = {1, 1};
    requireRefused(*target2, bad, "DAN ][ EPROM flag with no EPROM");
    assert(!std::filesystem::exists("session-dan2-a.po") && !std::filesystem::exists("session-dan2-b.po"));
}

// ── 41: CCS 7710 ─────────────────────────────────────────────────────────
// The 6850 in slot 2 ($C0A0 control/status, $C0A1 data), on CCS's PROMs
// (a pattern stands in); a second card in slot 3 on POM2's page.
void ccs7710()
{
    std::puts("ccs7710 (kind 41)");
    constexpr auto profile = SystemProfile::AppleIIPlus;
    auto source = machine(profile);
    Memory& m = source->memory();
    auto withProms = std::make_unique<Ccs7710Card>(2);
    Blob hi(256), lo(256);
    for (size_t i = 0; i < 256; ++i) { hi[i] = uint8_t(i * 3 & 0x0F); lo[i] = uint8_t((i >> 2) & 0x0F); }
    assert(withProms->loadProms(hi, lo));
    auto* ccs = withProms.get();
    m.slotBus().plug(2, std::move(withProms));
    m.slotBus().plug(3, std::make_unique<Ccs7710Card>(3));
    settle(*source, profile);
    m.memWrite(0xC0A0, 0x03);                                 // master reset
    m.memWrite(0xC0A0, 0x95);                                 // ÷16, 8N1, receive interrupt on
    m.memWrite(0xC0A1, 'X');                                  // a byte out
    ccs->receive('A'); ccs->receive('B'); ccs->receive('C');  // three in: one in RDR, two on the line
    assert(ccs->slotIrqAsserted());
    const SessionArchive saved = capture(*source);
    assert(saved.slots[2].kind == Card::Ccs7710 && saved.slots[3].kind == Card::Ccs7710);
    assert(saved.slots[2].identity.size() == 2 + 256 && saved.slots[3].identity == (Blob{1, 0}));

    auto target = machine(SystemProfile::AppleIIe);
    requireLoad(*target, saved);
    auto* restored = at<Ccs7710Card>(*target, 2);
    assert(encode(capture(*target)) == encode(saved));
    assert(restored->rom() == ccs->rom());
    assert(restored->slotIrqAsserted());                      // the line, on THIS machine's bus
    assert(restored->bytesWritten() == 0);                    // the paper stays the host's
    Memory& t = target->memory();
    assert(m.memRead(0xC0A1) == 'A' && t.memRead(0xC0A1) == 'A');
    // The cable was unplugged at the load: what was still on the line never
    // arrives there; the original takes its next byte.
    assert((m.memRead(0xC0A0) & 0x01) && !(t.memRead(0xC0A0) & 0x01));
    assert(!restored->slotIrqAsserted());

    // With the line quiet on both, they run on as one.
    (void)m.memRead(0xC0A1); (void)m.memRead(0xC0A1);
    const SessionArchive quiet = capture(*source);
    auto target2 = machine(SystemProfile::AppleIIe);
    requireLoad(*target2, quiet);
    for (Memory* side : { &m, &target2->memory() }) {
        side->memWrite(0xC0A1, 'Y'); side->memWrite(0xC0B0, 0x15); side->memWrite(0xC0B1, 'Z');
    }
    assert(at<Ccs7710Card>(*target2, 2)->bytesWritten() == 1);
    same(*source, *target2);

    auto bad = saved; bad.slots[2].state[4 + 7] = 1;          // a queue on the line
    requireRefused(*target2, bad, "CCS 7710 with bytes on the line");
    bad = saved; bad.slots[2].state[4 + 6] = 4;
    requireRefused(*target2, bad, "CCS 7710 status flags");
    bad = saved; bad.slots[2].identity = {1, 1};
    requireRefused(*target2, bad, "CCS 7710 PROM flag with no PROM");
}
} // namespace

int main()
{
    softCard();
    softCard2();
    alsCpm();
    applicard();
    premiumSoftCard();
    workstation();
    liron();
    dan2();
    ccs7710();
    std::puts("session_cards_cpu: OK");
    return 0;
}
