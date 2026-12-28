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

//
// card_snapshot_contract_test — TODO G5-2. `card_snapshot_state_test.cpp`
// asserts the RIGHT thing for six named cards; this one asserts the CONTRACT
// for every card in the catalog, so a card added tomorrow is covered for free.
// Four properties, per card:
//
//   P1  save -> load into a FRESH card -> save again reproduces the blob
//       (the only way to see the PRIVATE fields the bus cannot read back),
//       and re-loading a card's own blob into itself is a no-op.
//   P2  a foreign blob (another card's, or junk, or null) leaves the card
//       exactly as it was — the property MachineSnapshot.cpp:199-201 relies on.
//   P3  every truncation of a valid blob, and a valid blob with junk appended,
//       parses to either "unchanged" or "the captured state" — never a hybrid.
//   P4  the restored card and the original answer the next 600 bus accesses
//       identically, register byte for register byte and IRQ line included.
//
// Caught on first run: PhasorCard rejecting its own blob whenever the mode
// register held an un-named value, and LironCard restoring an IWM whose clock
// then jumped the whole rewind depth forward.
//
// Two additions (2026-09-16). The bare constructors below leave the ROM-gated
// cards without firmware, so a Liron never enabled a drive and the 68705 on
// the mouse never ran — which is how two lossy restores went unseen. Those
// cards are ALSO built through SlotCardFactory, with the shipped dumps; that
// half found the Liron flushing its restored write window into the drive and
// the 68705 loader halving the mouse's timer. And every key of the slot
// catalog must map to an entry here, so a new card cannot be left out.
#include "CffaCard.h"
#include "Cffa3000Card.h"
#include "ClockCard.h"
#include "DiskIICard.h"
#include "scsi/AppleScsiCard.h"
#include "EchoPlusCard.h"
#include "EchoPlusTMS5220Card.h"
#include "FourPlayCard.h"
#include "SnesMaxCard.h"
#include "AppleParallelCard.h"
#include "GrapplerCard.h"
#include "GrapplerClassicCard.h"
#include "LeChatMauveCard.h"
#include "LironCard.h"
#include "Mockingboard.h"
#include "MouseCard.h"
#include "MouseCardAppleWin.h"
#include "PhasorCard.h"
#include "PrinterCard.h"
#include "ProDOSHardDiskCard.h"
#include "SmartPortCard.h"
#include "SoftCardZ80.h"
#include "AlsCpmCard.h"
#include "SoftCardIICard.h"
#include "ApplicardCard.h"
#include "PremiumSoftCard.h"
#include "SaturnCard.h"
#include "Ccs7710Card.h"
#include "Dan2Card.h"
#include "EzColorCard.h"
#include "VidexUltratermCard.h"
#include "SuperSerialCard.h"
#include "TranswarpCard.h"
#include "SlinkyCard.h"
#include "SamCard.h"
#include "AlfMusicCard.h"
#include "MountainMusicSystem.h"
#include "PorteParoleCard.h"
#include "PassportMidiCard.h"
#include "card_replay_witness_cases.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "VidexVideotermCard.h"
#include "VidHDCard.h"
#include "WorkstationCard.h"
#include "SlotCardCatalog.h"
#include "SlotCardFactory.h"
#include "SlotPeripheral.h"
#include "Debugger.h"
#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"

#include <cassert>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace pom2;

namespace {

using Blob = std::vector<uint8_t>;
using Maker = std::function<std::unique_ptr<SlotPeripheral>()>;

// `legacyLens`: the lengths of the card's older, complete formats (a blob
// written before an optional tail was appended). Loading one applies the
// captured head and DEFAULTS for the tail — legal, and not a hybrid as long
// as nothing of the live state leaks into it, which P3 checks by loading
// the same prefix into a card with another history.
struct Entry { const char* name; Maker make; std::vector<size_t> legacyLens = {}; };

uint32_t rnd(uint32_t& s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }

// Drive the card through every window a guest can touch, deterministically.
void drive(SlotPeripheral& c, uint32_t seed)
{
    uint32_t s = seed;
    for (int i = 0; i < 400; ++i) {
        const uint32_t r = rnd(s);
        switch (r % 6) {
        case 0: c.deviceSelectWrite(uint8_t(r >> 8) & 0x0F, uint8_t(r >> 16)); break;
        case 1: (void)c.deviceSelectRead(uint8_t(r >> 8) & 0x0F); break;
        case 2: c.slotRomWrite(uint8_t(r >> 8), uint8_t(r >> 16)); break;
        case 3: (void)c.slotRomRead(uint8_t(r >> 8)); break;
        case 4: c.advanceCycles(int((r >> 8) % 97) + 1); break;
        case 5: c.expansionRomWrite(uint16_t((r >> 8) & 0x7FE), uint8_t(r >> 20)); break;
        }
    }
}

// A second history, $C0nX-heavy with long waits: the one that walks a
// Liron with firmware into WRITE mode with a drive enabled, where the plain
// `drive()` above never gets. It is what exposed the restore that flushed
// the IWM's write window (P1c).
void driveLong(SlotPeripheral& c, uint32_t seed)
{
    for (int i = 0; i < 400; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const uint32_t v = seed >> 8;
        const uint8_t low4 = static_cast<uint8_t>(v & 0x0F);
        switch ((v >> 4) & 3) {
        case 0: c.deviceSelectWrite(low4, static_cast<uint8_t>(v >> 8)); break;
        case 1: (void)c.deviceSelectRead(low4); break;
        case 2: c.advanceCycles(static_cast<int>((v >> 8) & 0x3FF)); break;
        default: (void)c.slotRomRead(static_cast<uint8_t>(v >> 8)); break;
        }
    }
}

Blob cap(const SlotPeripheral& c) { Blob b; c.appendSnapshotState(b); return b; }

void hexdiff(const Blob& a, const Blob& b)
{
    std::printf("      lenA=%zu lenB=%zu\n", a.size(), b.size());
    size_t n = a.size() < b.size() ? a.size() : b.size();
    int shown = 0;
    for (size_t i = 0; i < n && shown < 12; ++i)
        if (a[i] != b[i]) { std::printf("      [%zu] %02X != %02X\n", i, a[i], b[i]); ++shown; }
}

int failures = 0;

// A card may write NO snapshot state only if it is named here, with the
// reason. An empty blob used to be printed and passed, which turned six of
// the seven contract phases off for that card with no failure (bug hunt
// 2026-11-01 round 2, test quality #1): a card that LOST its snapshot
// override would have gone green.
const std::map<std::string, const char*> kStateless = {
    {"FourPlayCard",    "four joysticks read live from the host; no latch"},
    {"SamCard",         "an 8-bit DAC; its stamped output is dropped on a time jump (onTimeJump)"},
    {"MusicSystemCard2", "the far end of a cable: every register it carries is MusicSystemCard1's"},
    {"PrinterCard",     "synthetic printer; what it printed is irreversible, nothing latched"},
    {"WorkstationCard", "bare, with no firmware nothing runs; Workstation+ROM carries state"},
};

void check(const Entry& e)
{
    // ---- P1: round-trip fidelity ------------------------------------
    auto a = e.make();
    drive(*a, 0x1234567u);
    Blob ba = cap(*a);
    if (ba.empty()) {
        const auto why = kStateless.find(e.name);
        if (why == kStateless.end()) {
            std::printf("  %-22s FAIL: no snapshot state (empty blob) and not declared "
                        "stateless in kStateless\n", e.name);
            ++failures;
        } else {
            std::printf("  %-22s stateless by design: %s\n", e.name, why->second);
        }
    }
    else {
        auto b = e.make();
        b->loadSnapshotState(ba.data(), ba.size());
        Blob bb = cap(*b);
        if (bb != ba) {
            std::printf("  %-22s P1 FAIL: restore is lossy\n", e.name);
            hexdiff(ba, bb);
            ++failures;
        }
        // ---- P1b: self-reload must be a no-op -----------------------
        a->loadSnapshotState(ba.data(), ba.size());
        Blob ba2 = cap(*a);
        if (ba2 != ba) {
            std::printf("  %-22s P1b FAIL: self-reload changed state\n", e.name);
            hexdiff(ba, ba2);
            ++failures;
        }
    }

    // ---- P1c: round-trip fidelity after the long history -------------
    // Eight seeds: whether a given history ends mid-write is luck, and one
    // seed (0xC0FFEE ^ 5) is known to.
    for (uint32_t k = 0; k < 8; ++k) {
        auto a2 = e.make();
        driveLong(*a2, 0xC0FFEEu ^ k);
        const Blob b1 = cap(*a2);
        if (!b1.empty()) {
            auto b2 = e.make();
            b2->loadSnapshotState(b1.data(), b1.size());
            const Blob b2b = cap(*b2);
            if (b2b != b1) {
                std::printf("  %-22s P1c FAIL: restore is lossy after long history #%u\n",
                            e.name, static_cast<unsigned>(k));
                hexdiff(b1, b2b);
                ++failures;
                break;
            }
        }
    }

    // ---- P2: foreign blob must be ignored ---------------------------
    static const Blob kForeign(64, 0xAB);
    {
        auto c = e.make();
        drive(*c, 0x99u);
        Blob before = cap(*c);
        c->loadSnapshotState(kForeign.data(), kForeign.size());
        Blob after = cap(*c);
        if (after != before) {
            std::printf("  %-22s P2 FAIL: foreign blob mutated the card\n", e.name);
            hexdiff(before, after); ++failures;
        }
        // Every other card's blob is foreign too.
        c->loadSnapshotState(nullptr, 0);
        Blob after2 = cap(*c);
        if (after2 != before) {
            std::printf("  %-22s P2b FAIL: null blob mutated the card\n", e.name); ++failures;
        }
    }

    // ---- P3: truncation of our OWN blob must not misparse ------------
    if (!ba.empty()) {
        auto c = e.make();
        drive(*c, 0x99u);
        Blob before = cap(*c);
        // A complete legacy prefix may apply captured/default state; other
        // prefixes must leave live state alone. A hybrid is never legal.
        // Liron's versioned captures additionally require strict unchanged
        // state for every truncation (testLironAtomicRejection below).
        auto rc = e.make(); drive(*rc, 0x99u); rc->onReset();
        const Blob fresh = cap(*rc);
        // Every length through the header and the tail, a prime stride
        // through the bulk in between: exhaustive for every small blob, and
        // linear rather than quadratic for the 64-128 KB RAM images (Z80
        // cards, Saturn), which timed this test out under coverage.
        auto nextLen = [&](size_t n) {
            const size_t edge = 512;
            if (n + 1 < edge || n + 1 + edge >= ba.size()) return n + 1;
            return std::min(n + 4093, ba.size() - edge);
        };
        for (size_t n = 0; n < ba.size(); n = nextLen(n)) {
            auto d = e.make();
            drive(*d, 0x99u);
            d->loadSnapshotState(ba.data(), n);      // truncated
            Blob after = cap(*d);
            if (after != before && after != ba && after != fresh) {
                bool legacyParse = false;
                if (std::find(e.legacyLens.begin(), e.legacyLens.end(), n) != e.legacyLens.end()) {
                    auto other = e.make();
                    drive(*other, 0x1234u);
                    other->loadSnapshotState(ba.data(), n);
                    legacyParse = cap(*other) == after;   // the prefix alone decided it
                }
                if (!legacyParse) {
                    std::printf("  %-22s P3 FAIL: truncation to %zu/%zu is a hybrid state\n",
                                e.name, n, ba.size());
                    ++failures;
                    break;
                }
            }
        }
        // Oversized: valid blob with junk appended.
        auto d = e.make();
        // Rev C requires the declared variable-length buffers and RAM to
        // consume the record exactly. Oversized records are refused atomically.
        const Blob expected = std::string(e.name) == "AppleScsiRevC" ? cap(*d) : ba;
        Blob over = ba; over.insert(over.end(), 512, 0x5A);
        d->loadSnapshotState(over.data(), over.size());
        Blob after = cap(*d);
        if (after != expected) {
            std::printf("  %-22s P3b FAIL: trailing junk changed the parse\n", e.name);
            hexdiff(expected, after); ++failures;
        }
    }

// ---- P4: behavioural equivalence over the next N cycles ---------
    if (!ba.empty()) {
        auto ref = e.make();
        drive(*ref, 0x1234567u);           // same history as `a`
        Blob br = cap(*ref);
        auto res = e.make();
        res->loadSnapshotState(br.data(), br.size());
        uint32_t s = 0xBEEF01u;
        for (int i = 0; i < 600; ++i) {
            const uint32_t r = rnd(s);
            const uint8_t d4 = uint8_t(r >> 8) & 0x0F;
            const uint8_t d8 = uint8_t(r >> 8);
            uint8_t x1 = 0, x2 = 0;
            switch (r % 5) {
            case 0: x1 = ref->deviceSelectRead(d4); x2 = res->deviceSelectRead(d4); break;
            case 1: x1 = ref->slotRomRead(d8);      x2 = res->slotRomRead(d8);      break;
            case 2: ref->deviceSelectWrite(d4, uint8_t(r >> 16));
                    res->deviceSelectWrite(d4, uint8_t(r >> 16)); break;
            case 3: ref->slotRomWrite(d8, uint8_t(r >> 16));
                    res->slotRomWrite(d8, uint8_t(r >> 16)); break;
            case 4: ref->advanceCycles(int((r >> 8) % 131) + 1);
                    res->advanceCycles(int((r >> 8) % 131) + 1); break;
            }
            if (x1 != x2) {
                std::printf("  %-22s P4 FAIL: read diverges at step %d (%02X vs %02X)\n",
                            e.name, i, x1, x2); ++failures; break;
            }
            if (ref->slotIrqAsserted() != res->slotIrqAsserted()) {
                std::printf("  %-22s P4 FAIL: IRQ line diverges at step %d (%d vs %d)\n",
                            e.name, i, (int)ref->slotIrqAsserted(), (int)res->slotIrqAsserted());
                ++failures; break;
            }
        }
    }
}

}  // namespace

void testLironAtomicRejection()
{
    pom2::LironCard saved(5), live(5);
    drive(saved, 0x1234567u);
    drive(live, 0x99u);
    const Blob blob = cap(saved), before = cap(live);
    assert(blob != before);
    for (std::size_t n = 0; n < blob.size(); ++n) {
        live.loadSnapshotState(blob.data(), n);
        if (cap(live) != before) {
            std::fprintf(stderr, "Liron truncated snapshot changed live state at %zu/%zu\n", n, blob.size());
            assert(false);
        }
    }
    assert(blob[3] == '2');
    const auto get32 = [&](std::size_t at) {
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k) v |= static_cast<uint32_t>(blob[at + k]) << (8 * k);
        return v;
    };
    const std::size_t iwmBytes = get32(4), busAt = 8 + iwmBytes;
    pom2::SmartPortBusDevice probe;
    const auto mandatory = busAt + probe.loadSnapshotState(blob.data() + busAt, blob.size() - busAt) + 2;
    std::size_t next = mandatory;
    std::vector<std::size_t> corruptAt{4, 8, busAt};
    for (int drive = 0; drive < pom2::LironCard::kDrives; ++drive) {
        corruptAt.push_back(next);     // mechanism length
        corruptAt.push_back(next + 4); // mechanism magic
        next += 4 + get32(next);
    }
    for (auto at : corruptAt) {
        Blob malformed = blob;
        malformed[at] = 0xFF;
        live.loadSnapshotState(malformed.data(), malformed.size());
        assert(cap(live) == before && "malformed nested Liron section mutated live state");
    }
    // Known LIR1 layouts: no mechanism tail, mechanisms only, then clock,
    // then the full media mask. New captures always require all sections.
    for (auto bytes : {mandatory, next, next + 8, next + 12}) {
        Blob legacy(blob.begin(), blob.begin() + bytes);
        legacy[3] = '1';
        pom2::LironCard restored(5);
        restored.loadSnapshotState(legacy.data(), legacy.size());
        const auto migrated = cap(restored);
        assert(std::equal(blob.begin() + 4, blob.begin() + mandatory, migrated.begin() + 4));
        if (bytes == blob.size()) assert(migrated == blob);
    }
}

// P5, end to end: Step Back and Run Back with a card that has a processor of
// its own. A rewind frame holds the card's blob and, beside it, what the
// processor owed the 6502's time (its replay pacing); a replay must arrive on
// the present exactly — registers, RAM, the card's blob and pacing bit for
// bit — or the verb is given up. A field of the blob or of the pacing that
// did not round-trip, or that followed the host, would refuse every Step
// Back with that card, and these cases would say so.
namespace {

struct CardMark {
    uint64_t cycle = 0;
    uint16_t pc = 0;
    uint8_t probe = 0;   // a byte the card's processor keeps changing
    Blob card;
    bool operator==(const CardMark& o) const {
        return cycle == o.cycle && pc == o.pc && probe == o.probe && card == o.card;
    }
};

// $0800 INC $10 / JMP $0800: the 6502's side, while the card's processor runs.
void loadSpinLoop(Memory& mem, M6502& cpu)
{
    const uint8_t program[] = {0xE6, 0x10, 0x4C, 0x00, 0x08};
    for (std::size_t i = 0; i < sizeof program; ++i)
        mem.memWrite(static_cast<uint16_t>(0x0800 + i), program[i]);
    cpu.setProgramCounter(0x0800);
}

void goBackWith(EmulationController& ctl, SlotPeripheral* card, const char* what,
                const std::function<uint8_t(Memory&)>& probe)
{
    using Mode = EmulationController::Mode;
    const auto mark = [&] {
        auto st = ctl.lockState();
        CardMark m;
        m.cycle = st.memory().getCycleCounter();
        m.pc = st.cpu().getProgramCounter();
        m.probe = probe(st.memory());
        card->appendSnapshotState(m.card);
        return m;
    };
    ctl.rewind().setEnabled(true);
    ctl.setMode(Mode::Running);
    for (int i = 0; i < 6; ++i) ctl.tickFrame();
    ctl.setMode(Mode::Stopped);
    std::vector<CardMark> forward{mark()};
    for (int i = 0; i < 40; ++i) { ctl.requestStep(1); ctl.tickFrame(); forward.push_back(mark()); }
    assert(forward.back().card != forward.front().card && "the card's processor did not run");
    assert(forward.back().probe != forward.front().probe && "the card's processor did not run");
    for (std::size_t i = forward.size() - 1; i-- > 0;) {
        if (!ctl.debugStepBack()) {
            std::fprintf(stderr, "%s: a Step Back was refused (%zu steps from the stop)\n",
                         what, forward.size() - 1 - i);
            assert(false);
        }
        assert(ctl.debugger().lastHit().reason == Debugger::Reason::StepBack);
        assert(mark() == forward[i] && "the card landed where it never was");
    }
    // No breakpoint: Run Back replays every frame of the ring, each checked
    // against the next one's record, and lands on the oldest.
    ctl.setRunBackBudget(std::chrono::hours(1));
    uint64_t oldest = 0;
    { auto st = ctl.lockState(); oldest = ctl.rewind().oldestCycle(); }
    if (!ctl.debugRunBack()) {
        std::fprintf(stderr, "%s: Run Back was given up\n", what);
        assert(false);
    }
    assert(ctl.debugger().lastHit().reason == Debugger::Reason::RunBackStart);
    assert(mark().cycle == oldest);
    std::printf("[P5] %s: Step Back lands, Run Back reaches the oldest frame\n", what);
}

// Z80 loop on the card's own RAM: LD HL,$9000 / INC (HL) / JR -3.
constexpr uint8_t kZ80Spin9000[] = {0x21, 0x00, 0x90, 0x34, 0x18, 0xFD};

// The Applicard runs its 2 KB boot ROM out of reset; this one is the loop,
// so no dump is needed.
void testGoingBackWithTheApplicard()
{
    EmulationController ctl;
    std::vector<uint8_t> rom(ApplicardCard::kRomBytes, 0x00);
    std::copy(std::begin(kZ80Spin9000), std::end(kZ80Spin9000), rom.begin());
    auto owned = std::make_unique<ApplicardCard>();
    ApplicardCard* card = owned.get();
    assert(card->loadRom(rom));
    {
        auto st = ctl.lockState();
        loadSpinLoop(st.memory(), st.cpu());
        st.memory().slotBus().plug(4, std::move(owned));
    }
    goBackWith(ctl, card, "Applicard",
               [card](Memory&) { Blob b; card->appendSnapshotState(b); return b[4 + 3 + 32 + 0x9000]; });
}

// The SoftCard II in boot mode: the 6502's latch feeds its Z80 a loader that
// plants the loop at $8000 (A15 high: its own RAM) and jumps there.
void testGoingBackWithTheSoftCardII()
{
    EmulationController ctl;
    auto owned = std::make_unique<SoftCardIICard>();
    SoftCardIICard* card = owned.get();
    const uint8_t loader[] = {0x21, 0x00, 0x90,                 // LD HL,$9000
                              0x3E, 0x34, 0x32, 0x00, 0x80,     // $8000 INC (HL)
                              0x3E, 0x18, 0x32, 0x01, 0x80,     // $8001 JR $8000
                              0x3E, 0xFD, 0x32, 0x02, 0x80,
                              0xC3, 0x00, 0x80};                // JP $8000
    for (uint8_t b : loader) { card->deviceSelectWrite(0, b); card->advanceCycles(20); }
    assert(card->cardRam(0x8000) == 0x34 && card->cardRam(0x8001) == 0x18 && card->cardRam(0x8002) == 0xFD);
    assert(card->z80().getState().pc >= 0x8000);
    {
        auto st = ctl.lockState();
        loadSpinLoop(st.memory(), st.cpu());
        st.memory().slotBus().plug(4, std::move(owned));
    }
    goBackWith(ctl, card, "SoftCard II", [card](Memory&) { return card->cardRam(0x9000); });
}

// The Premium SoftCard //e: its Z80 runs in the //e's aux RAM, which only
// the RAM witness sees (the card's blob is its registers and its own DRAM).
void testGoingBackWithThePremiumSoftCard()
{
    EmulationController ctl;
    PremiumSoftCard* card = nullptr;
    {
        auto st = ctl.lockState();
        Memory& mem = st.memory();
        mem.setIIEMode(true);
        loadSpinLoop(mem, st.cpu());
        auto owned = std::make_unique<PremiumSoftCard>();
        card = owned.get();
        owned->setMemory(&mem);
        mem.slotBus().plug(PremiumSoftCard::kAuxSlot, std::move(owned));
        // Z80 $0000 (aux): LD HL,$6000 / INC (HL) / JR -3.
        const uint8_t prog[] = {0x21, 0x00, 0x60, 0x34, 0x18, 0xFD};
        for (std::size_t i = 0; i < sizeof prog; ++i) mem.auxPhysical(static_cast<uint16_t>(i)) = prog[i];
        mem.memWrite(0xC07E, 0x00);                                    // reset, onto $0000
        mem.memWrite(0xC07E, PremiumSoftCard::kRun | PremiumSoftCard::kRunOutOfReset);
    }
    assert(card->z80Running());
    goBackWith(ctl, card, "Premium SoftCard //e",
               [](Memory& mem) { return mem.auxPhysicalPeek(0, 0x6000); });
}

// The SoftCard holds the bus: the 6502 is parked on the STA that granted it
// and every step, forward or replayed, is one Z80 instruction.
void testGoingBackWhileTheSoftCardHoldsTheBus()
{
    EmulationController ctl;
    SoftCardZ80* card = nullptr;
    {
        auto st = ctl.lockState();
        Memory& mem = st.memory();
        auto owned = std::make_unique<SoftCardZ80>();
        card = owned.get();
        owned->setMemory(&mem);
        owned->setCpu(&st.cpu());
        mem.slotBus().plug(4, std::move(owned));
        // Z80 $0000 = 6502 $1000: LD HL,$6000 (6502 $7000) / INC (HL) / JR -3,
        // never giving the bus back. 6502 $0300: LDA #$00 / STA $C400 / JMP *.
        const uint8_t z80[] = {0x21, 0x00, 0x60, 0x34, 0x18, 0xFD};
        for (std::size_t i = 0; i < sizeof z80; ++i) mem.memWrite(static_cast<uint16_t>(0x1000 + i), z80[i]);
        const uint8_t grant[] = {0xA9, 0x00, 0x8D, 0x00, 0xC4, 0x4C, 0x05, 0x03};
        for (std::size_t i = 0; i < sizeof grant; ++i) mem.memWrite(static_cast<uint16_t>(0x0300 + i), grant[i]);
        st.cpu().setProgramCounter(0x0300);
    }
    goBackWith(ctl, card, "SoftCard (Z80 holding the bus)", [card](Memory& mem) {
        assert(card->dmaActive() && "the Z80 gave the bus back");
        return mem.peekCpuView(0x7000);
    });
}

// The ALS card holds the bus with its Z80 on its own RAM, at 6 MHz: a NOP is
// 0.68 of a bus cycle, so several Steps fall in one CPU cycle — each exactly
// one instruction (dmaStepOne). Step Back must land on each of them, the
// replay stopping on the cycle AND the card's place in it (dmaPhase); until
// 2026-12-04 a Step was dmaRun(1), two NOPs at a time.
void testGoingBackWhileTheAlsCardHoldsTheBus()
{
    EmulationController ctl;
    AlsCpmCard* card = nullptr;
    {
        auto st = ctl.lockState();
        Memory& mem = st.memory();
        auto owned = std::make_unique<AlsCpmCard>();
        card = owned.get();
        owned->setMemory(&mem);
        owned->setCpu(&st.cpu());
        // Z80 $0000 (bank 0 = Apple $9000): JP $E000. Card RAM $E000:
        // LD HL,$E800 / INC (HL) / NOP / NOP / JR $E003, never giving the bus
        // back. 6502 $0300: LDA #$00 / STA $C400 / JMP *.
        const uint8_t boot[] = {0xC3, 0x00, 0xE0};
        for (std::size_t i = 0; i < sizeof boot; ++i) mem.memWrite(static_cast<uint16_t>(0x9000 + i), boot[i]);
        const uint8_t loop[] = {0x21, 0x00, 0xE8, 0x34, 0x00, 0x00, 0x18, 0xFB};
        for (std::size_t i = 0; i < sizeof loop; ++i) owned->pokeCardRam(static_cast<uint16_t>(0xE000 + i), loop[i]);
        mem.slotBus().plug(4, std::move(owned));
        const uint8_t grant[] = {0xA9, 0x00, 0x8D, 0x00, 0xC4, 0x4C, 0x05, 0x03};
        for (std::size_t i = 0; i < sizeof grant; ++i) mem.memWrite(static_cast<uint16_t>(0x0300 + i), grant[i]);
        st.cpu().setProgramCounter(0x0300);
    }
    goBackWith(ctl, card, "ALS CP/M Card (Z80 on its own RAM)", [card](Memory&) {
        assert(card->dmaActive() && "the Z80 gave the bus back");
        return card->cardRam(0xE800);
    });
}

// A Step Back's landing re-executes the frames before the one it restores, to
// rebuild the video log (soft-switch events, the published frame, the beam-
// time write log), and keeps that log only if the run-up ends ON the frame:
// its cycle and, in it, the card's phase. Here the ALS Z80 flips PAGE2 and
// writes the text page between NOPs on its own RAM, so Steps share cycles and
// every frame has events. After each Step Back the video log must be the
// forward run's at that instruction — not a log the restore emptied, nor one
// that stopped short of the frame.
void testAlsStepBackRebuildsTheVideoLog()
{
    using Mode = EmulationController::Mode;
    EmulationController ctl;
    AlsCpmCard* card = nullptr;
    {
        auto st = ctl.lockState();
        Memory& mem = st.memory();
        auto owned = std::make_unique<AlsCpmCard>();
        card = owned.get();
        owned->setMemory(&mem);
        owned->setCpu(&st.cpu());
        // Z80 $0000 (bank 0 = Apple $9000): JP $E000. Card RAM $E000:
        // LD HL,$7400 (Apple $0400) / INC (HL) / LD ($6055),A (PAGE2 on) /
        // 4 NOPs / LD ($6054),A (PAGE2 off) / 3 NOPs / JR $E003.
        const uint8_t boot[] = {0xC3, 0x00, 0xE0};
        for (std::size_t i = 0; i < sizeof boot; ++i) mem.memWrite(static_cast<uint16_t>(0x9000 + i), boot[i]);
        const uint8_t loop[] = {0x21, 0x00, 0x74, 0x34, 0x32, 0x55, 0x60, 0x00, 0x00, 0x00, 0x00,
                                0x32, 0x54, 0x60, 0x00, 0x00, 0x00, 0x18, 0xF0};
        for (std::size_t i = 0; i < sizeof loop; ++i) owned->pokeCardRam(static_cast<uint16_t>(0xE000 + i), loop[i]);
        mem.slotBus().plug(4, std::move(owned));
        const uint8_t grant[] = {0xA9, 0x00, 0x8D, 0x00, 0xC4, 0x4C, 0x05, 0x03};
        for (std::size_t i = 0; i < sizeof grant; ++i) mem.memWrite(static_cast<uint16_t>(0x0300 + i), grant[i]);
        st.cpu().setProgramCounter(0x0300);
    }
    struct Mark {
        uint64_t cycle = 0;
        double phase = 0.0;
        Blob card, video;
        uint64_t publishedStart = 0, validFrom = 0;
    };
    const auto mark = [&] {
        auto st = ctl.lockState();
        Mark m;
        m.cycle = st.memory().getCycleCounter();
        m.phase = card->dmaPhase();
        card->appendSnapshotState(m.card);
        st.memory().appendSdkVideoState(m.video);
        // Memory::appendSdkVideoState: frame start, published start, valid-
        // from (u64 each), quiet frames (u32), armed (u8), ... The last two
        // fields before `armed` count the log's history, not what it holds
        // (a restore re-bases them), so they are compared by meaning below.
        assert(m.video.size() > 29);
        for (int i = 0; i < 8; ++i) {
            m.publishedStart |= uint64_t(m.video[8 + i]) << (8 * i);
            m.validFrom |= uint64_t(m.video[16 + i]) << (8 * i);
        }
        std::fill(m.video.begin() + 16, m.video.begin() + 28, uint8_t{0});
        return m;
    };
    ctl.rewind().setEnabled(true);
    ctl.setMode(Mode::Running);
    for (int i = 0; i < 6; ++i) ctl.tickFrame();
    ctl.setMode(Mode::Stopped);
    std::vector<Mark> forward{mark()};
    for (int i = 0; i < 40; ++i) { ctl.requestStep(1); ctl.tickFrame(); forward.push_back(mark()); }
    int shared = 0;
    for (std::size_t i = 1; i < forward.size(); ++i)
        if (forward[i].cycle == forward[i - 1].cycle) ++shared;
    assert(shared > 0 && "no two Steps shared a cycle: the case tests nothing");
    {
        auto st = ctl.lockState();
        std::size_t page2 = 0;
        for (const Memory::VideoEvent& e : st.memory().displayFrame().events)
            if (e.kind == Memory::VideoEventKind::Page2) ++page2;
        assert(page2 > 100 && "the Z80 flipped no page in the published frame");
    }
    for (std::size_t i = forward.size() - 1; i-- > 0;) {
        if (!ctl.debugStepBack()) {
            std::fprintf(stderr, "ALS video log: a Step Back was refused (%zu steps from the stop)\n",
                         forward.size() - 1 - i);
            assert(false);
        }
        const Mark back = mark();
        assert(back.cycle == forward[i].cycle && back.phase == forward[i].phase &&
               back.card == forward[i].card && "the Step Back landed on another instruction");
        if (back.video != forward[i].video) {
            std::fprintf(stderr, "ALS video log: after the Step Back to step %zu the video log is not "
                                 "the forward run's\n", i);
            assert(false);
        }
        assert(back.validFrom <= back.publishedStart && "the rebuilt write log does not cover the published frame");
    }
    std::printf("[P5] ALS CP/M Card: every Step Back rebuilds the forward run's video log\n");
}

// RAM the 6502 stores into and reads back later, out of its view when the
// machine stops: another RamWorks bank, a Saturn bank written under the
// ROM, a Slinky's RAM disk, a video card's own VRAM (a Videoterm's or an
// UltraTerm's behind a $CC00 window moved on, an E-Z Color's behind its data
// port). The 6502 stores there what a card answered from
// a count no frame records (as a clock card answers from the host's time),
// then clears A. The registers, the cycle and the 64 KiB the CPU sees agree
// with the original run whatever the card answered; only that RAM says a
// replay took another path, and a Step Back must then be refused. A card
// that answers the same every time replays exactly: it lands.
// The same for a card's REGISTERS a program reads back later (a 6522's
// latch, a NIC's PacketPage or TX buffer, a mouse's PIA, a 6551's control
// register) and for latches that choose what the machine shows or plays
// (the VidHD's border colour, the RVB Graph's colours, the A.L.F.'s and the
// four-DAC S.A.M.'s registers): the "same answer" half is the guard against
// the worse error, a card whose witness refuses an exact replay.
enum class OutOfSight { RamWorksBank, Saturn, Slinky, Videoterm, UltraTerm, EzColor,
                        Mockingboard, Phasor, Echo, EchoTms, Alf, MegaSam, PassportMidi,
                        VidHd, RvbGraph, Uthernet, Uthernet2, Mouse, Ssc, Grappler };

const char* outOfSightName(OutOfSight where)
{
    switch (where) {
    case OutOfSight::RamWorksBank: return "RamWorks bank 1";
    case OutOfSight::Saturn:       return "Saturn 128K";
    case OutOfSight::Slinky:       return "Slinky";
    case OutOfSight::Videoterm:    return "Videoterm VRAM";
    case OutOfSight::UltraTerm:    return "UltraTerm VRAM";
    case OutOfSight::EzColor:      return "E-Z Color VRAM";
    case OutOfSight::Mockingboard: return "Mockingboard 6522 T1 latch";
    case OutOfSight::Phasor:       return "Phasor 6522 T1 latch";
    case OutOfSight::Echo:         return "SSI263 card FILFREQ";
    case OutOfSight::EchoTms:      return "Echo+ (TMS5220) 6522 T1 latch";
    case OutOfSight::Alf:          return "A.L.F. SN76489 tone register";
    case OutOfSight::MegaSam:      return "MEGA Audio S.A.M. DAC latch";
    case OutOfSight::PassportMidi: return "Passport MIDI 6840 latch";
    case OutOfSight::VidHd:        return "VidHD border colour";
    case OutOfSight::RvbGraph:     return "RVB Graph colour registers";
    case OutOfSight::Uthernet:     return "Uthernet I PacketPage";
    case OutOfSight::Uthernet2:    return "Uthernet II TX buffer";
    case OutOfSight::Mouse:        return "Mouse Interface PIA DDRA";
    case OutOfSight::Ssc:          return "Super Serial 6551 control";
    case OutOfSight::Grappler:     return "Grappler data latch";
    }
    return "?";
}

void goBackOverRamOutOfSight(OutOfSight where, uint8_t step, bool expectLanding)
{
    using Mode = EmulationController::Mode;
    struct Answers final : SlotPeripheral {
        uint8_t next = 0x5A;                    // not in any snapshot
        uint8_t step = 0;
        std::string_view name() const override { return "unrecorded state test"; }
        uint8_t deviceSelectRead(uint8_t) override { const uint8_t v = next; next += step; return v; }
    };
    const char* what = outOfSightName(where);
    EmulationController ctl;
    std::function<uint8_t(Memory&)> stored;
    uint8_t expected = 0x5A;                    // what `stored` reads after the same answer
    uint16_t stop = 0, landing = 0;             // the INC $11, the instruction before it
    uint16_t lastBytes = 0;                     // that instruction's length...
    uint64_t landingCycles = 0;                 // ...and its cycles
    {
        auto st = ctl.lockState();
        Memory& mem = st.memory();
        std::vector<uint8_t> program;
        switch (where) {
        case OutOfSight::RamWorksBank:
            // LDA #1 / STA $C073 (bank 1) / LDA $C0B0 / STA $C005 (RAMWRT) /
            // STA $6000 / STA $C004 / LDA #0 / STA $C073 (bank 0).
            mem.setIIEMode(true);
            mem.setRamWorksBanks(4);
            program = {0xA9,0x01, 0x8D,0x73,0xC0, 0xAD,0xB0,0xC0, 0x8D,0x05,0xC0, 0x8D,0x00,0x60,
                       0x8D,0x04,0xC0, 0xA9,0x00, 0x8D,0x73,0xC0};
            lastBytes = 3; landingCycles = 4;
            stored = [](Memory& m) { return m.auxPhysicalPeek(1, 0x6000); };
            break;
        case OutOfSight::Saturn: {
            // LDA $C0B0 / BIT $C0C1 / BIT $C0C1 (read ROM, write the card's
            // bank 2) / STA $D000 / LDA #0.
            auto card = std::make_unique<SaturnCard>();
            const SaturnCard* saturn = card.get();
            card->setMemory(&mem);
            mem.slotBus().plug(4, std::move(card));
            program = {0xAD,0xB0,0xC0, 0x2C,0xC1,0xC0, 0x2C,0xC1,0xC0, 0x8D,0x00,0xD0, 0xA9,0x00};
            lastBytes = 2; landingCycles = 2;
            stored = [saturn](Memory&) { return saturn->inhRead(0xD000); };
            break;
        }
        case OutOfSight::Slinky: {
            // LDA $C0B0 / LDX #0 / STX $C0C0-$C0C2 (address 0) / STA $C0C3 / LDA #0.
            auto card = std::make_unique<SlinkyCard>(4);
            const SlinkyCard* slinky = card.get();
            mem.slotBus().plug(4, std::move(card));
            program = {0xAD,0xB0,0xC0, 0xA2,0x00, 0x8E,0xC0,0xC0, 0x8E,0xC1,0xC0, 0x8E,0xC2,0xC0,
                       0x8D,0xC3,0xC0, 0xA9,0x00};
            lastBytes = 2; landingCycles = 2;
            stored = [slinky](Memory&) { return slinky->ramAt(0); };
            break;
        }
        case OutOfSight::Videoterm:
        case OutOfSight::UltraTerm: {
            // LDA $C400 (the card takes $C800) / LDA $C0B0 / STA $CC00 (VRAM
            // byte 0 through the window) / STA $C0C4 (the window moves to
            // the second quarter: byte 0 is out of the CPU's view) / LDA #0.
            const uint8_t* vram = nullptr;
            if (where == OutOfSight::Videoterm) {
                auto card = std::make_unique<VidexVideotermCard>(4);
                vram = card->vram();
                mem.slotBus().plug(4, std::move(card));
            } else {
                auto card = std::make_unique<VidexUltratermCard>(4);
                vram = card->vram();
                mem.slotBus().plug(4, std::move(card));
            }
            program = {0xAD,0x00,0xC4, 0xAD,0xB0,0xC0, 0x8D,0x00,0xCC, 0x8D,0xC4,0xC0, 0xA9,0x00};
            lastBytes = 2; landingCycles = 2;
            stored = [vram](Memory&) { return vram[0]; };
            break;
        }
        case OutOfSight::EzColor: {
            // LDA $C0B0 / LDX #0 / STX $C0C1 / LDX #$40 / STX $C0C1 (write
            // address $0000) / 4 NOP / STA $C0C0 (VRAM byte 0, at the VDP's
            // next access slot) / 4 NOP / LDX #1 / STX $C0C1 / LDX #0 /
            // STX $C0C1 (read address $0001: the prefetch replaces the byte
            // the read-ahead latch held, so only the VRAM keeps it) / 4 NOP /
            // LDA #0. Eight cycles between VRAM accesses: always in a slot.
            auto card = std::make_unique<EzColorCard>();
            const EzColorCard* ez = card.get();
            mem.slotBus().plug(4, std::move(card));
            program = {0xAD,0xB0,0xC0, 0xA2,0x00, 0x8E,0xC1,0xC0, 0xA2,0x40, 0x8E,0xC1,0xC0,
                       0xEA,0xEA,0xEA,0xEA, 0x8D,0xC0,0xC0, 0xEA,0xEA,0xEA,0xEA,
                       0xA2,0x01, 0x8E,0xC1,0xC0, 0xA2,0x00, 0x8E,0xC1,0xC0,
                       0xEA,0xEA,0xEA,0xEA, 0xA9,0x00};
            lastBytes = 2; landingCycles = 2;
            stored = [ez](Memory&) { return ez->vdp().vramData()[0]; };
            break;
        }
        case OutOfSight::Mockingboard:
        case OutOfSight::Phasor: {
            // LDA $C0B0 / STA $C406 (the first 6522's T1 latch, low: no
            // timer reload; its timers run on meanwhile) / LDA #0.
            if (where == OutOfSight::Mockingboard) {
                auto card = std::make_unique<MockingboardCard>(4);
                card->setCpu(&st.cpu());
                const MockingboardCard* mb = card.get();
                mem.slotBus().plug(4, std::move(card));
                stored = [mb](Memory&) { return mb->peekViaRegister(0, 6); };
            } else {
                auto card = std::make_unique<PhasorCard>(4);
                card->setCpu(&st.cpu());
                const PhasorCard* ph = card.get();
                mem.slotBus().plug(4, std::move(card));
                stored = [ph](Memory&) { return ph->peekViaRegister(0, 6); };
            }
            program = {0xAD,0xB0,0xC0, 0x8D,0x06,0xC4, 0xA9,0x00};
            lastBytes = 2; landingCycles = 2;
            break;
        }
        case OutOfSight::Echo: {
            // LDA $C0B0 / STA $C404 (the SSI263's FILFREQ) / LDA #0.
            auto card = std::make_unique<EchoPlusCard>(4);
            card->setCpu(&st.cpu());
            const EchoPlusCard* echo = card.get();
            mem.slotBus().plug(4, std::move(card));
            program = {0xAD,0xB0,0xC0, 0x8D,0x04,0xC4, 0xA9,0x00};
            lastBytes = 2; landingCycles = 2;
            stored = [echo](Memory&) { return echo->snapshotChip().regs[4]; };
            break;
        }
        case OutOfSight::EchoTms: {
            // LDA $C0B0 / STA $C406 (the 6522's T1 latch, low) / LDA #0. The
            // blob: 'ETS' 2, the TMS5220's 170 bytes, then the 6522's
            // (ORA ORB DDRA DDRB ACR PCR SR, then the T1 latch, low first).
            auto card = std::make_unique<EchoPlusTMS5220Card>(4);
            card->setCpu(&st.cpu());
            const EchoPlusTMS5220Card* tms = card.get();
            mem.slotBus().plug(4, std::move(card));
            program = {0xAD,0xB0,0xC0, 0x8D,0x06,0xC4, 0xA9,0x00};
            lastBytes = 2; landingCycles = 2;
            stored = [tms](Memory&) { Blob b; tms->appendSnapshotState(b); return b[4 + 170 + 7]; };
            break;
        }
        case OutOfSight::Alf:
        case OutOfSight::MegaSam: {
            // LDA $C0B0 / STA $C0C0 / LDA #0. The A.L.F.'s first chip takes
            // the byte as data for its latched register (R0, a tone): bits
            // 0-5 land in bits 4-9. The four-DAC S.A.M.'s DAC 0 latches it.
            if (where == OutOfSight::Alf) {
                auto card = std::make_unique<AlfMusicCard>(4);
                const AlfMusicCard* alf = card.get();
                mem.slotBus().plug(4, std::move(card));
                stored = [alf](Memory&) {
                    return static_cast<uint8_t>((alf->registers(0).reg[0] >> 4) & 0x3F); };
                expected = 0x5A & 0x3F;
            } else {
                auto card = std::make_unique<SamCard>(4, SamCard::Variant::MegaAudio);
                const SamCard* sam = card.get();
                mem.slotBus().plug(4, std::move(card));
                stored = [sam](Memory&) { return sam->code(0); };
            }
            program = {0xAD,0xB0,0xC0, 0x8D,0xC0,0xC0, 0xA9,0x00};
            lastBytes = 2; landingCycles = 2;
            break;
        }
        case OutOfSight::PassportMidi: {
            // LDA $C0B0 / STA $C0C3 (the 6840's timer 1 latch, low byte
            // behind the MSB buffer) / LDA #0. The blob: 'PMI?' then the
            // PTM's tag and timer 1's latch, low first.
            auto card = std::make_unique<PassportMidiCard>(4);
            const PassportMidiCard* midi = card.get();
            mem.slotBus().plug(4, std::move(card));
            program = {0xAD,0xB0,0xC0, 0x8D,0xC3,0xC0, 0xA9,0x00};
            lastBytes = 2; landingCycles = 2;
            stored = [midi](Memory&) { Blob b; midi->appendSnapshotState(b); return b[8]; };
            break;
        }
        case OutOfSight::VidHd: {
            // LDA $C0B0 / STA $C034 (BORDERCOLOR, latched off the bus) /
            // LDA #0. The blob: tag, version, $C022, $C029, $C034, $C035.
            auto card = std::make_unique<VidHDCard>(4);
            const VidHDCard* vid = card.get();
            mem.slotBus().plug(4, std::move(card));
            program = {0xAD,0xB0,0xC0, 0x8D,0x34,0xC0, 0xA9,0x00};
            lastBytes = 2; landingCycles = 2;
            stored = [vid](Memory&) { Blob b; vid->appendSnapshotState(b); return b[7]; };
            break;
        }
        case OutOfSight::RvbGraph: {
            // LDA $C0B0 / STA $C0F0 (control: CT = 15 - the high nibble) /
            // STA $C70F (C0 = 15 - the low nibble) / LDA #0. Slot 7, the
            // RVB Graph's.
            auto card = std::make_unique<LeChatMauveCard>(7, LeChatMauveCard::Variant::RvbGraph);
            const LeChatMauveCard* rvb = card.get();
            mem.slotBus().plug(7, std::move(card));
            program = {0xAD,0xB0,0xC0, 0x8D,0xF0,0xC0, 0x8D,0x0F,0xC7, 0xA9,0x00};
            lastBytes = 2; landingCycles = 2;
            stored = [rvb](Memory&) {
                const auto& r = rvb->rvbGraph();
                return static_cast<uint8_t>(((15 - r.textColour) << 4) | (15 - r.c[0])); };
            break;
        }
        case OutOfSight::Uthernet: {
            // LDA $C0B0 / LDX #$58 / STX $C0CA / LDX #$01 / STX $C0CB
            // (PacketPage pointer $0158, the Individual Address) / STA $C0CC
            // (its low byte) / LDA #0. No backend: nothing from the host.
            auto card = std::make_unique<UthernetCard>(4);
            const UthernetCard* nic = card.get();
            mem.slotBus().plug(4, std::move(card));
            program = {0xAD,0xB0,0xC0, 0xA2,0x58, 0x8E,0xCA,0xC0, 0xA2,0x01, 0x8E,0xCB,0xC0,
                       0x8D,0xCC,0xC0, 0xA9,0x00};
            lastBytes = 2; landingCycles = 2;
            stored = [nic](Memory&) { return nic->chip().packetPage()[0x158]; };
            break;
        }
        case OutOfSight::Uthernet2: {
            // IND set; LDA $C0B0 / LDX #$40 / STX $C0C5 / LDX #$00 / STX $C0C6
            // (address $4000, the TX buffer) / STA $C0C7 / LDA #0.
            auto card = std::make_unique<UthernetIICard>(4);
            const UthernetIICard* nic = card.get();
            card->chip().setModeRegister(kW5100MrInd);   // or there is no address port
            mem.slotBus().plug(4, std::move(card));
            program = {0xAD,0xB0,0xC0, 0xA2,0x40, 0x8E,0xC5,0xC0, 0xA2,0x00, 0x8E,0xC6,0xC0,
                       0x8D,0xC7,0xC0, 0xA9,0x00};
            lastBytes = 2; landingCycles = 2;
            stored = [nic](Memory&) { return nic->chip().txBufferBytes()[0]; };
            break;
        }
        case OutOfSight::Mouse:
        case OutOfSight::Ssc: {
            // LDA $C0B0 / STA $C0C0 (the mouse's PIA: DDRA while CRA.2 is
            // clear) or STA $C0CB (the 6551's control register) / LDA #0.
            // From the blobs: the PIA's DDRA is its byte 10, after the card's
            // bridge and the 68705; the control register is the SSC's byte 5.
            const uint8_t low = where == OutOfSight::Mouse ? 0xC0 : 0xCB;
            if (where == OutOfSight::Mouse) {
                auto card = std::make_unique<MouseCard>(4);
                const MouseCard* mouse = card.get();
                mem.slotBus().plug(4, std::move(card));
                stored = [mouse](Memory&) {
                    Blob b; mouse->appendSnapshotState(b);
                    return b[MouseCard::kSnapshotBytes - MC6821::kSnapshotBytes + 10]; };
            } else {
                auto card = std::make_unique<SuperSerialCard>(4);
                const SuperSerialCard* ssc = card.get();
                mem.slotBus().plug(4, std::move(card));
                stored = [ssc](Memory&) { Blob b; ssc->appendSnapshotState(b); return b[5]; };
            }
            program = {0xAD,0xB0,0xC0, 0x8D,low,0xC0, 0xA9,0x00};
            lastBytes = 2; landingCycles = 2;
            break;
        }
        case OutOfSight::Grappler: {
            // LDA $C0B0 / STA $C0C1 (the data latch, no strobe: nothing is
            // printed) / LDA #0. The blob: 'GPC' 1, then the latch.
            auto card = std::make_unique<GrapplerClassicCard>(4);
            const GrapplerClassicCard* gr = card.get();
            mem.slotBus().plug(4, std::move(card));
            program = {0xAD,0xB0,0xC0, 0x8D,0xC1,0xC0, 0xA9,0x00};
            lastBytes = 2; landingCycles = 2;
            stored = [gr](Memory&) { Blob b; gr->appendSnapshotState(b); return b[4]; };
            break;
        }
        }
        stop = static_cast<uint16_t>(0x0800 + program.size());
        landing = static_cast<uint16_t>(stop - lastBytes);
        program.insert(program.end(), {0xE6, 0x11, 0x4C, 0x00, 0x08});   // INC $11 / JMP $0800
        for (std::size_t i = 0; i < program.size(); ++i)
            mem.memWrite(static_cast<uint16_t>(0x0800 + i), program[i]);
        st.cpu().setProgramCounter(0x0800);
        auto answers = std::make_unique<Answers>();
        answers->step = step;
        mem.slotBus().plug(3, std::move(answers));
    }
    ctl.rewind().setEnabled(true);
    ctl.setMode(Mode::Running);
    for (int i = 0; i < 4; ++i) ctl.tickFrame();
    {
        auto st = ctl.lockState();
        ctl.debugger().addBreakpoint(stop);
        Debugger::Gate gate; gate.ignore = 30;   // thirty turns into the next frame
        ctl.debugger().setBreakpointGate({stop, {}}, gate);
        ctl.syncDebugHook();
    }
    ctl.tickFrame();
    assert(ctl.getMode() == Mode::Stopped);
    struct Seen { uint16_t pc; uint8_t a, stored; uint64_t cycle;
        bool operator==(const Seen& o) const {
            return pc == o.pc && a == o.a && stored == o.stored && cycle == o.cycle; } };
    const auto seen = [&] {
        auto st = ctl.lockState();
        return Seen{st.cpu().getProgramCounter(), st.cpu().getAccumulator(),
                    stored(st.memory()), st.memory().getCycleCounter()};
    };
    const Seen before = seen();
    assert(before.pc == stop);
    { auto st = ctl.lockState(); assert(ctl.debugCanStepBack() && "nothing says this stretch cannot be replayed"); }
    if (expectLanding) {
        if (before.stored != expected) {
            std::fprintf(stderr, "%s: stored $%02X, expected $%02X\n", what, before.stored, expected);
            assert(false && "the program did not store where the case says");
        }
        if (!ctl.debugStepBack()) {
            std::fprintf(stderr, "%s: an exact replay was refused\n", what);
            assert(false);
        }
        const Seen after = seen();
        assert(after.pc == landing && after.cycle == before.cycle - landingCycles);
    } else {
        if (ctl.debugStepBack()) {
            std::fprintf(stderr, "%s: a replay that stored other bytes there was landed on\n", what);
            assert(false);
        }
        assert(seen() == before && "the machine is not as it was");
        assert(ctl.debugger().lastHit().reason == Debugger::Reason::Breakpoint);
    }
    std::printf("[P5] %s, %s answer: %s\n", what, step ? "a changing" : "the same",
                expectLanding ? "Step Back lands" : "Step Back refused");
}

void testGoingBackOverRamOutOfSight()
{
    for (OutOfSight where : {OutOfSight::RamWorksBank, OutOfSight::Saturn, OutOfSight::Slinky,
                             OutOfSight::Videoterm, OutOfSight::UltraTerm, OutOfSight::EzColor,
                             OutOfSight::Mockingboard, OutOfSight::Phasor, OutOfSight::Echo,
                             OutOfSight::EchoTms, OutOfSight::Alf, OutOfSight::MegaSam,
                             OutOfSight::PassportMidi, OutOfSight::VidHd, OutOfSight::RvbGraph,
                             OutOfSight::Uthernet, OutOfSight::Uthernet2, OutOfSight::Mouse,
                             OutOfSight::Ssc, OutOfSight::Grappler}) {
        goBackOverRamOutOfSight(where, /*step=*/1, /*expectLanding=*/false);
        goBackOverRamOutOfSight(where, /*step=*/0, /*expectLanding=*/true);
    }
}

}  // namespace

// A Mockingboard music capture (VGM / YM) keeps a Step Back's replays out:
// they re-execute the past, not music played now. Each verb adds only the
// one register re-sync (2 chips x 14) of the machine where it landed; before
// 2026-12-04 every replayed AY write and every frame restore went into the
// file. The program writes AY register 0 in a loop through the 6522.
std::size_t ayCaptureWritesAfter(int stepBacks)
{
    using Mode = EmulationController::Mode;
    EmulationController ctl;
    MockingboardCard* card = nullptr;
    {
        auto st = ctl.lockState();
        Memory& mem = st.memory();
        auto owned = std::make_unique<MockingboardCard>(4);
        card = owned.get();
        mem.slotBus().plug(4, std::move(owned));
        const uint8_t program[] = {
            0xA9, 0xFF, 0x8D, 0x03, 0xC4, 0xA9, 0x07, 0x8D, 0x02, 0xC4,   // DDRA=$FF DDRB=$07
            0xA9, 0x00, 0x8D, 0x01, 0xC4, 0xA9, 0x07, 0x8D, 0x00, 0xC4,   // $080A latch reg 0
            0xA9, 0x04, 0x8D, 0x00, 0xC4, 0xE6, 0x10, 0xA5, 0x10,
            0x8D, 0x01, 0xC4, 0xA9, 0x06, 0x8D, 0x00, 0xC4,               // write ++$10
            0xA9, 0x04, 0x8D, 0x00, 0xC4, 0x4C, 0x0A, 0x08};
        for (std::size_t i = 0; i < sizeof program; ++i)
            mem.memWrite(static_cast<uint16_t>(0x0800 + i), program[i]);
        st.cpu().setProgramCounter(0x0800);
    }
    ctl.rewind().setEnabled(true);
    { auto st = ctl.lockState(); card->startAyCapture(17030); }
    ctl.setMode(Mode::Running);
    for (int i = 0; i < 6; ++i) ctl.tickFrame();
    ctl.setMode(Mode::Stopped);
    for (int i = 0; i < stepBacks; ++i) {
        const bool back = ctl.debugStepBack();
        assert(back && "a Step Back over a Mockingboard was refused");
        (void)back;
    }
    pom2::aymusic::Capture capture;
    { auto st = ctl.lockState(); capture = card->stopAyCapture(); }
    return capture.writes.size();
}

void testAyCaptureLeavesReplaysOut()
{
    const std::size_t plain = ayCaptureWritesAfter(0);
    const std::size_t back = ayCaptureWritesAfter(3);
    if (back != plain + 3 * 28) {
        std::fprintf(stderr, "AY capture: %zu writes, %zu after three Step Backs (want +84)\n", plain, back);
        assert(false);
    }
    std::printf("[P5] Mockingboard: an AY capture records no replayed write\n");
}

int main()
{
    testAyCaptureLeavesReplaysOut();
    testLironAtomicRejection();
    testGoingBackWithTheApplicard();
    testGoingBackWithTheSoftCardII();
    testGoingBackWithThePremiumSoftCard();
    testGoingBackWhileTheSoftCardHoldsTheBus();
    testGoingBackWhileTheAlsCardHoldsTheBus();
    testAlsStepBackRebuildsTheVideoLog();
    testGoingBackOverRamOutOfSight();
    replaycases::runAll();
    std::vector<Entry> cards = {
        { "DiskIICard",        [] { return std::unique_ptr<SlotPeripheral>(new DiskIICard(6)); } },
        { "ProDOSHardDisk",    [] { return std::unique_ptr<SlotPeripheral>(new ProDOSHardDiskCard(7)); } },
        { "CffaCard",          [] { return std::unique_ptr<SlotPeripheral>(new CffaCard(7)); } },
        { "Cffa3000Card",      [] { return std::unique_ptr<SlotPeripheral>(new Cffa3000Card(7)); } },
        { "SmartPortCard",     [] { return std::unique_ptr<SlotPeripheral>(new SmartPortCard(5)); } },
        { "AppleScsiRevC",     [] { return std::make_unique<pom2::scsi::AppleScsiCard>(
                                       std::array<uint8_t, 16384>{}); } },
        { "SuperDrive",        [] {
            auto card = std::make_unique<SmartPortCard>(5);
            card->setSuperDriveMode(true);
            return card;
        } },
        { "LironCard",         [] { return std::unique_ptr<SlotPeripheral>(new LironCard(5)); } },
        { "MockingboardAC",    [] { return std::unique_ptr<SlotPeripheral>(new MockingboardCard(4)); } },
        { "MockingboardSndI", [] { return std::unique_ptr<SlotPeripheral>(new MockingboardCard(4, MockingboardCard::Variant::SoundI)); },
                               // Without the SC-01A's clock remainder, as 1.3.3 wrote it.
                               { 6 + 2 * pom2::Via6522::kSnapshotBytes + 2 * pom2::Ay3_8910::kSnapshotBytes + 6 } },
        { "MockingboardSndII", [] { return std::unique_ptr<SlotPeripheral>(new MockingboardCard(4, MockingboardCard::Variant::SoundII)); } },
        { "MegaAudio",         [] { return std::unique_ptr<SlotPeripheral>(new MockingboardCard(4, MockingboardCard::Variant::MegaAudio)); } },
        { "PhasorCard",        [] { return std::unique_ptr<SlotPeripheral>(new PhasorCard(4)); } },
        { "EchoPlusCard",      [] { return std::unique_ptr<SlotPeripheral>(new EchoPlusCard(3)); } },
        { "EchoPlusTMS",       [] { return std::unique_ptr<SlotPeripheral>(new EchoPlusTMS5220Card(3)); },
                               // The versioned prefix alone, as written before the DC tail.
                               { 4 + 170 + pom2::Via6522::kSnapshotBytes + 2 +
                                 2 * pom2::Ay3_8910::kSnapshotBytes + 2 * 84 + 24 + 2 + 1 + 4 } },
        { "SuperSerialCard",   [] { return std::unique_ptr<SlotPeripheral>(new SuperSerialCard(2)); } },
        // 36 = the original blob, 45 = with the hold tail (2026-11-01); 54
        // adds the DATA_OUT phase (2026-11-07).
        { "ClockCard",         [] { return std::unique_ptr<SlotPeripheral>(new ClockCard(4)); },
                               { 36, 45 } },
        { "MouseCardAppleWin", [] { return std::unique_ptr<SlotPeripheral>(new MouseCardAppleWin(4)); } },
        { "MouseCard",         [] { return std::unique_ptr<SlotPeripheral>(new MouseCard(4)); } },
        { "FourPlayCard",      [] { return std::unique_ptr<SlotPeripheral>(new FourPlayCard(4)); } },
        { "SnesMaxCard",       [] { return std::unique_ptr<SlotPeripheral>(new SnesMaxCard(4)); } },
        { "TranswarpCard",     [] { return std::unique_ptr<SlotPeripheral>(new TranswarpCard(3)); } },
        { "SlinkyCard",        [] { return std::unique_ptr<SlotPeripheral>(new SlinkyCard(4)); } },
        { "SamCard",           [] { return std::unique_ptr<SlotPeripheral>(new SamCard(4)); } },
        { "SamMegaAudio",      [] { return std::unique_ptr<SlotPeripheral>(new SamCard(4, SamCard::Variant::MegaAudio)); } },
        { "MusicSystemCard1",  [] { return std::unique_ptr<SlotPeripheral>(new pom2::MusicSystemCard1()); } },
        { "MusicSystemCard2",  [] { return std::unique_ptr<SlotPeripheral>(new pom2::MusicSystemCard2()); } },
        { "AlfMusicCard",      [] { return std::unique_ptr<SlotPeripheral>(new pom2::AlfMusicCard(4)); } },
        { "PorteParole",       [] { return std::unique_ptr<SlotPeripheral>(new PorteParoleCard(4)); } },
        { "PassportMidi",      [] { return std::unique_ptr<SlotPeripheral>(new pom2::PassportMidiCard(2)); } },
        { "GrapplerCard",      [] { return std::unique_ptr<SlotPeripheral>(new GrapplerCard(1)); } },
        { "GrapplerClassic",   [] { return std::unique_ptr<SlotPeripheral>(new GrapplerClassicCard(1)); } },
        { "AppleParallel",     [] { return std::unique_ptr<SlotPeripheral>(new AppleParallelCard(1)); } },
        { "VidexVideoterm",    [] { return std::unique_ptr<SlotPeripheral>(new VidexVideotermCard(3)); } },
        { "VidHD",             [] { return std::unique_ptr<SlotPeripheral>(new VidHDCard(3)); } },
        { "PrinterCard",       [] { return std::unique_ptr<SlotPeripheral>(new PrinterCard(1)); } },
        { "UthernetCard",      [] { return std::unique_ptr<SlotPeripheral>(new UthernetCard(3)); } },
        { "UthernetIICard",    [] { return std::unique_ptr<SlotPeripheral>(new UthernetIICard(3)); } },
        { "LeChatMauveFeline", [] { return std::unique_ptr<SlotPeripheral>(new LeChatMauveCard(7)); } },
        { "LeChatMauveEve",    [] { return std::unique_ptr<SlotPeripheral>(new LeChatMauveCard(7, LeChatMauveCard::Variant::Eve)); } },
        { "SoftCardZ80",       [] { return std::unique_ptr<SlotPeripheral>(new SoftCardZ80()); } },
        { "AlsCpmCard",        [] { return std::unique_ptr<SlotPeripheral>(new AlsCpmCard()); } },
        { "SoftCardIICard",    [] { return std::unique_ptr<SlotPeripheral>(new SoftCardIICard()); } },
        { "ApplicardCard",     [] { return std::unique_ptr<SlotPeripheral>(new ApplicardCard()); } },
        { "SaturnCard",        [] { return std::unique_ptr<SlotPeripheral>(new SaturnCard()); } },
        { "Ccs7710Card",       [] { return std::unique_ptr<SlotPeripheral>(new Ccs7710Card(1)); } },
        { "Dan2Card",          [] { return std::unique_ptr<SlotPeripheral>(new Dan2Card(7)); } },
        { "EzColorCard",       [] { return std::unique_ptr<SlotPeripheral>(new EzColorCard()); } },
        { "VidexUltraterm",    [] { return std::unique_ptr<SlotPeripheral>(new VidexUltratermCard(3)); } },
        { "PremiumSoftCard",   [] { return std::unique_ptr<SlotPeripheral>(new PremiumSoftCard()); } },
        { "WorkstationCard",   [] { return std::unique_ptr<SlotPeripheral>(new WorkstationCard(7)); } },
    };
    // The ROM-gated cards once more, as the machine builds them: through the
    // factory, with firmware. Skipped (and said so) where a dump is absent.
    const SlotCardFactory factory;
    const auto fromFactory = [&](const char* key, int slot) -> Maker {
        return [&factory, key, slot]() -> std::unique_ptr<SlotPeripheral> {
            SlotCardFactory::Request req;
            req.key = key;
            req.slot = slot;
            req.cpuIsCmos = true;
            req.profile = SystemProfile::AppleIIe;
            auto made = factory.create(req);
            if (!made.card || made.actualKey != key) return nullptr;
            return std::move(made.card);
        };
    };
    const std::vector<std::pair<const char*, Entry>> withFirmware = {
        { "liron",       { "Liron+ROM",       fromFactory("liron", 5) } },
        { "mouse",       { "MouseCard+ROM",   fromFactory("mouse", 4) } },
        { "cffa",        { "CffaCard+ROM",    fromFactory("cffa", 7) } },
        { "grappler",    { "Grappler+ROM",    fromFactory("grappler", 1) } },
        { "grappler1",   { "Grappler1+ROM",   fromFactory("grappler1", 1) } },
        { "pic",         { "PIC+ROM",         fromFactory("pic", 1) } },
        { "videoterm",   { "Videoterm+ROM",   fromFactory("videoterm", 3) } },
        { "workstation", { "Workstation+ROM", fromFactory("workstation", 7) } },
        { "smartport35", { "SmartPort35+ROM", fromFactory("smartport35", 5) } },
    };
    for (const auto& [key, e] : withFirmware) {
        // SKIP at the line start, so tools/check_ctest_skips.sh sees it: the
        // old "[Name] skipped:" shape matched none of its patterns, and a
        // missing dump silently dropped that card's firmware half on CI.
        if (!e.make()) { std::printf("SKIP %s: no %s firmware here\n", e.name, key); continue; }
        cards.push_back(e);
    }

    // Every catalog key is covered by an entry above.
    const std::map<std::string, std::string> keyToEntry = {
        {"diskii", "DiskIICard"}, {"hdv", "ProDOSHardDisk"}, {"cffa", "CffaCard"},
        {"cffa3", "Cffa3000Card"},
        {"smartport35", "SmartPortCard"}, {"superdrive", "SuperDrive"},
        {"liron", "LironCard"}, {"scsi-revc", "AppleScsiRevC"},
        {"ssc", "SuperSerialCard"}, {"printer", "PrinterCard"},
        {"grappler", "GrapplerCard"}, {"clock", "ClockCard"},
        {"uthernet", "UthernetCard"}, {"uthernet2", "UthernetIICard"},
        {"fujinet", "(FujiNetCard: its link is a live socket; snapshot pinned in fujinet_card_smoke)"},
        {"softcard", "SoftCardZ80"}, {"alscpm", "AlsCpmCard"}, {"softcard2", "SoftCardIICard"},
        {"applicard", "ApplicardCard"}, {"saturn", "SaturnCard"}, {"ccs7710", "Ccs7710Card"}, {"dan2", "Dan2Card"}, {"ezcolor", "EzColorCard"}, {"ultraterm", "VidexUltraterm"}, {"chatmauve", "LeChatMauveFeline"},
        {"mouse", "MouseCard"}, {"mouseaw", "MouseCardAppleWin"},
        {"mockingboard", "MockingboardAC"}, {"mockingboard_c", "MockingboardSndII"},
        {"mockingboard_i", "MockingboardSndI"}, {"megaaudio", "MegaAudio"},
        {"phasor", "PhasorCard"}, {"echoplus", "EchoPlusCard"},
        {"echoplus_tms", "EchoPlusTMS"},
        {"workstation", "WorkstationCard"}, {"4play", "FourPlayCard"},
        {"snesmax", "SnesMaxCard"},
        {"transwarp", "TranswarpCard"},
        {"slinky", "SlinkyCard"}, {"sam", "SamCard"}, {"megaaudio_sam", "SamMegaAudio"},
        {"alf", "AlfMusicCard"}, {"mcms1", "MusicSystemCard1"}, {"mcms2", "MusicSystemCard2"},
        {"porteparole", "PorteParole"}, {"passportmidi", "PassportMidi"},
        {"grappler1", "GrapplerClassic"}, {"pic", "AppleParallel"},
        {"videoterm", "VidexVideoterm"}, {"vidhd", "VidHD"},
    };
    std::set<std::string> names;
    for (const auto& e : cards) names.insert(e.name);
    for (const auto& t : kCardTypes) {
        if (!t.key || !*t.key) continue;
        const auto it = keyToEntry.find(t.key);
        if (it == keyToEntry.end()) {
            std::printf("catalog key '%s' has no entry in this test — add one\n", t.key);
            ++failures;
        } else if (it->second[0] != '(' && !names.count(it->second)) {
            std::printf("catalog key '%s' maps to missing entry '%s'\n", t.key,
                        it->second.c_str());
            ++failures;
        }
    }

    for (auto& e : cards) { std::printf("[%s]\n", e.name); check(e); }
    std::printf("\n%d failures\n", failures);
    // Return normally so stdio flushes the card-specific diagnostics in CI.
    if (failures != 0) return 1;
    std::printf("card_snapshot_contract: OK\n");
    return 0;
}
