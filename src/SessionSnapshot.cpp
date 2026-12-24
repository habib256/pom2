// POM2 — GPL-3.0-or-later
#include "SessionSnapshot.h"
#include "SessionIIc.h"
#include "SessionCardsCpu.h"
#include "DiskIICard.h"
#include "ClockCard.h"
#include "Ay3_8910.h"
#include "MachineSnapshot.h"
#include "Memory.h"
#include "Mockingboard.h"
#include "EchoPlusCard.h"
#include "PhasorCard.h"
#include "Ssi263.h"
#include "NoSlotClock.h"
#include "FastChip.h"
#include "ZipChip.h"
#include "SnesMaxCard.h"
#include "SlinkyCard.h"
#include "SessionMedia.h"
#include "SlotBus.h"
#include "WorkstationCard.h"
#include "SnapshotIO.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>

namespace pom2 {
namespace {
using Card = SessionArchive::Card;
using Blob = std::vector<uint8_t>;

bool sameCardIdentity(const SessionArchive::Slot& live, const SessionArchive::Slot& saved)
{
    if (live.kind != saved.kind) return false;
    // A Sound/Speech I saved before its SC-01A ROM travelled ({3} alone) took
    // the loading computer's roms/sc01a.bin: a card that runs one ({3} + ROM)
    // or none ({3, 0}) is the machine it named (SessionMachine.cpp).
    if (live.kind == Card::Mockingboard && saved.identity == Blob{3} &&
        !live.identity.empty() && live.identity[0] == 3) return true;
    if (live.kind != Card::HardDisk) return live.identity == saved.identity;
    // Some HDV sessions captured the mounted size over the ROM at $CnFC-$CnFD.
    // The embedded media supply those bytes after restore. Check the rest of the ROM.
    return live.identity.size() == 256 && saved.identity.size() == 256 &&
           std::equal(live.identity.begin(), live.identity.begin() + 0xFC, saved.identity.begin()) &&
           std::equal(live.identity.begin() + 0xFE, live.identity.end(), saved.identity.begin() + 0xFE);
}

// All three card envelopes end in complete SSI-263 rewind records. Call only
// on output from the card or after the detached card validated the envelope.
void resetSessionSpeechCursors(Card kind, Blob& bytes)
{
    const int chips = kind == Card::Phasor ? 2 :
                      (kind == Card::EchoPlus || kind == Card::SoundII ? 1 : 0);
    for (int chip = 1; chip <= chips; ++chip) {
        auto* state = bytes.data() + bytes.size() - chip * Ssi263::kSnapshotBytes;
        std::fill(state + 14, state + 30, 0);
        state[14] = state[0] & 0x3f;
    }
}
bool safeMockingboardState(const Blob& bytes, bool speech, bool megaAudio, bool sc)
{
    // Current MBS3 layout. Canonical replay below checks all other fields.
    const size_t size = 6 + 2 * Via6522::kSnapshotBytes + 2 * Ay3_8910::kSnapshotBytes +
                        (speech ? Ssi263::kSnapshotBytes : sc ? 6 : 0);
    const uint8_t variant = speech ? 1 : sc ? 3 : megaAudio ? 2 : 0;   // MockingboardCard::Variant
    // The SC-01A's clock remainder, four bytes, only when it is not zero.
    if ((bytes.size() != size && !(sc && bytes.size() == size + 4)) || bytes[3] != (speech ? 3 : 2) || bytes[4] != variant ||
        bytes[5] != (speech ? 0x1F : 0x0F)) return false;
    auto u32 = [&](size_t p) {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= uint32_t(bytes[p + i]) << (8 * i);
        return v;
    };
    for (int chip = 0; chip < 2; ++chip) {
        const size_t p = 6 + chip * Via6522::kSnapshotBytes;
        // Armed counters carry at most the 16-bit latch plus two cycles.
        // Negative/wild values would overflow signed subtraction on advance.
        // The MEGA Audio's T1 also sits one cycle on -1 ($FFFE shown) before
        // it reloads (Via6522::Quirks::t1ExtraCycles).
        const bool t1MegaAudioPast = megaAudio && u32(p + 9) == 0xFFFFFFFFu;
        if ((u32(p + 9) > 65537 && !t1MegaAudioPast) || u32(p + 17) > 65537) return false;
    }
    for (int chip = 0; chip < 2; ++chip) {
        const size_t p = 6 + 2 * Via6522::kSnapshotBytes + chip * Ay3_8910::kSnapshotBytes;
        if ((bytes[p + 16] & 0x70) || bytes[p + 17] > 3) return false;
    }
    return true;
}
bool safeClockState(const Blob& bytes)
{
    // CLK1: six shift bytes, edge/mode latches, offset, three timer words,
    // and three boolean lines — plus, since 2026-11-01, an optional 9-byte
    // tail: a Time Set's counter hold (flag + held instant, ClockCard.cpp),
    // and since 2026-11-07 a second one: DATA_OUT's pulse (level + cycles);
    // since 2026-11-30 a third, only under an accelerator: the fraction of a
    // standard-clock cycle not yet counted (ClockCard.h, an IEEE double that
    // the canonical round trip checks). The request byte can be 2
    // (ClockCard::appendSnapshotState).
    // The card's rewind loader accepts larger blobs and clamps invalid
    // timers; a session requires exact state.
    if ((bytes.size() != 36 && bytes.size() != 45 && bytes.size() != 54 && bytes.size() != 62) ||
        bytes[0] != 'C' ||
        bytes[1] != 'L' || bytes[2] != 'K' || bytes[3] != '1' ||
        bytes[11] > 7 || bytes[12] > 1 || bytes[33] > 1 || bytes[34] > 1 ||
        bytes[35] > 2 || (bytes.size() >= 45 && bytes[36] > 1) ||
        (bytes.size() >= 54 && bytes[45] > 1))
        return false;
    uint64_t offset = 0;
    for (int i = 0; i < 8; ++i) offset |= uint64_t(bytes[13 + i]) << (8 * i);
    constexpr uint64_t kMaxOffset = 400ull * 366 * 24 * 60 * 60;
    if (offset > kMaxOffset && offset < UINT64_MAX - kMaxOffset) return false;
    if (bytes.size() >= 45) {
        // The held Time-Set instant: releaseHeldCounter subtracts the host's
        // time from it, a signed overflow when it is near INT64_MIN, and an
        // offset its own loader refuses otherwise. 2^40 s is ±34 000 years.
        uint64_t held = 0;
        for (int i = 0; i < 8; ++i) held |= uint64_t(bytes[37 + i]) << (8 * i);
        constexpr uint64_t kMaxHeld = 1ull << 40;
        if (held > kMaxHeld && held < UINT64_MAX - kMaxHeld) return false;
    }
    uint32_t rate = 0;
    for (int i = 0; i < 4; ++i) rate |= uint32_t(bytes[21 + i]) << (8 * i);
    return rate == 0 || rate == 32 || rate == 64 || rate == 256 || rate == 2048;
}

// The clock the cards ran at, which no card record states whole: the
// accelerator multiplier they were last fanned out at (SlotBus::
// cardClockMultiplier), then the sub-tick each card's slot-bus divider
// carries (SlotBusClock.h) — machine state under an accelerator, where a CPU
// cycle is a fraction of a bus tick, and nothing on a stock machine. A load
// puts the multiplier back before any card takes its record (SessionClock)
// and the carries after; left out, a restored machine started on the stock
// clock (a Porte Parole recaptured differently, a Workstation Card refused
// its own pacing) and a 6522, a 6840, the 68705 or the VDP ran one tick off
// the timeline (session_catalog's accelerated pass, 2026-11-30). An optional
// core section, written only when one of them is not the stock value: an
// older build skips it.
constexpr char kBusClockSection[] = "BUSCLOCK";
constexpr std::size_t kBusClockBytes = 8 + 8 * SlotBus::kSlotCount;
constexpr double kMaxMultiplier = 64.0;   // the FASTChip's 16.6 MHz is 16.6x
struct BusClock {
    double multiplier = 1.0;
    std::array<double, SlotBus::kSlotCount> fractions{};
};
void putDouble(Blob& out, double v)
{
    uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof bits);
    for (int i = 0; i < 8; ++i) out.push_back(uint8_t(bits >> (8 * i)));
}
void appendBusClock(Memory& memory, Blob& core)
{
    const double multiplier = memory.slotBus().cardClockMultiplier();
    Blob payload;
    putDouble(payload, multiplier);
    bool any = multiplier != 1.0;
    for (int slot = 0; slot < SlotBus::kSlotCount; ++slot) {
        const auto* card = memory.slotBus().peripheral(slot);
        const double f = card ? card->busClockFraction() : 0.0;
        any = any || f != 0.0;
        putDouble(payload, f);
    }
    if (any) appendSessionCoreSection(core, kBusClockSection, payload);
}
bool readBusClock(const Blob& core, BusClock& out, std::string& error)
{
    out = BusClock{};
    Blob payload;
    bool found = false;
    if (!findSessionCoreSection(core, kBusClockSection, kBusClockBytes, payload, found, error)) return false;
    if (!found) return true;
    auto getDouble = [&](std::size_t at) {
        uint64_t bits = 0;
        for (int i = 0; i < 8; ++i) bits |= uint64_t(payload[at + std::size_t(i)]) << (8 * i);
        double v = 0.0;
        std::memcpy(&v, &bits, sizeof v);
        return v;
    };
    // Written only when one value is not the stock one, the multiplier in
    // [1/64, 64] (the slowest an accelerator goes is the FASTChip's 0.2; the
    // speed menu and slow motion are no part of it), each carry in [0, 1):
    // anything else is not ours (a NaN fails every range test). A multiplier
    // near 0 made the beam's ratio infinite, and the beam stood still.
    bool sane = payload.size() == kBusClockBytes;
    if (sane) {
        out.multiplier = getDouble(0);
        sane = out.multiplier >= 1.0 / kMaxMultiplier && out.multiplier <= kMaxMultiplier;
    }
    bool any = out.multiplier != 1.0;
    for (int slot = 0; sane && slot < SlotBus::kSlotCount; ++slot) {
        const double f = getDouble(8 + 8 * std::size_t(slot));
        sane = f >= 0.0 && f < 1.0;
        any = any || f != 0.0;
        out.fractions[std::size_t(slot)] = f;
    }
    if (!sane || !any) { out = BusClock{}; error = "invalid session bus clock section"; return false; }
    return true;
}
}  // namespace (anonymous)

// Slot 0 holds a card only on a //e with the Premium SoftCard in its
// auxiliary slot, which no Slot Config row shows: name it, or the user is
// sent looking for a "slot 0" the machine does not have.
std::string slotZeroRefusal(SlotPeripheral* card)
{
    return "sessions do not support the " + std::string(card->name()) +
           " (the //e auxiliary slot): switch it off in Devices > Z80 / CP/M cards first";
}

namespace {

bool configuration(Memory& memory, Blob& out, std::string& error)
{
    const auto* accelerator = memory.cpuSocketAccelerator();
    if (accelerator && !dynamic_cast<const ZipChip*>(accelerator) &&
        !dynamic_cast<const FastChip*>(accelerator)) {
        error = "unsupported session socket accelerator"; return false;
    }
    const auto* clock = memory.getNoSlotClock();
    out = {1, uint8_t(clock != nullptr), uint8_t(clock && clock->isEnabled()),
           uint8_t(clock ? clock->slot() : 0)};
    // [4] the socket part — 1 Zip Chip ([5] boots fast), 2 FASTChip ([5]
    // its power-on speed, 0-40).
    if (const auto* zip = dynamic_cast<const ZipChip*>(accelerator)) {
        out[0] = 2; out.push_back(1);
        out.push_back(zip->bootFast() ? 1 : 0);
    } else if (const auto* fast = dynamic_cast<const FastChip*>(accelerator)) {
        out[0] = 2; out.push_back(2);
        out.push_back(fast->powerOnSpeed());
    }
    return true;
}
bool describe(SlotPeripheral* card, SessionArchive::Slot& out, std::string& error)
{
    if (!card) return true;
    if (auto* disk = dynamic_cast<DiskIICard*>(card)) {
        out.kind = Card::DiskII;
        disk->appendSessionIdentity(out.identity);
    } else if (auto* mb = dynamic_cast<MockingboardCard*>(card)) {
        out.kind = mb->getVariant() == MockingboardCard::Variant::SoundII ? Card::SoundII : Card::Mockingboard;
        // The MEGA Audio is kind 2 with identity {2}, its Variant value
        // (docs/session-format.md); the A/C keeps an empty identity (`{0, 1}`
        // for a //c 4c with the held-byte readback), so every session saved
        // before it reads the same. A Sound/Speech I is {3} + its SC-01A ROM
        // when it runs one, {3, 0} when it runs none (2026-12-22: the phoneme
        // lengths come from it, so the rebuilt card must run the same; {3}
        // alone is what older builds wrote, and takes the local dump).
        if (mb->getVariant() == MockingboardCard::Variant::MegaAudio ||
            mb->getVariant() == MockingboardCard::Variant::SoundI)
            out.identity = {uint8_t(mb->getVariant())};
        if (mb->getVariant() == MockingboardCard::Variant::SoundI) {
            const auto rom = mb->sc01aRom();
            if (rom.empty()) out.identity.push_back(0);
            out.identity.insert(out.identity.end(), rom.begin(), rom.end());
        }
        if (mb->heldCoarseReadback()) out.identity = {0, 1};
        if (mb->takesC800())
            out.identity.insert(out.identity.end(), mb->panelRom().begin(), mb->panelRom().end());
    } else if (dynamic_cast<SnesMaxCard*>(card)) out.kind = Card::SnesMax;
    else if (auto* slinky = dynamic_cast<SlinkyCard*>(card)) {
        if (!slinky->romLoaded()) { error = "sessions require the Slinky firmware"; return false; }
        out.kind = Card::Slinky;
        slinky->appendSessionIdentity(out.identity);
    }
    else if (auto* clock = dynamic_cast<ClockCard*>(card)) {
        out.kind = Card::Clock;
        out.identity.push_back(clock->takesC800() ? 1 : 0);
        uint8_t value = 0;
        for (int i = 0; i < 256; ++i) {
            clock->peekSlotRom(uint8_t(i), value);
            out.identity.push_back(value);
        }
        if (clock->takesC800())
            for (int i = 0; i < 0x800; ++i) {
                clock->peekExpansionRom(uint16_t(i), value);
                out.identity.push_back(value);
            }
    }
    else return describeIIcSessionDevice(card, out, error);
    return true;
}
}

// ── PREWRITE: the copy of a sector being written (docs/session-format.md) ──
// u8 version (2; 1 lacks the write's last slot per track and still loads),
// u8 entry count (1-7), then per entry u8 slot (1-7, each once, ascending),
// u32 length and the card's record. An optional core
// section like BUSCLOCK: written only while a Disk II writes to a sector
// image, and an older build skips it.
namespace {
constexpr char kPreWriteSection[] = "PREWRITE";
constexpr std::size_t kMaxPreWriteEntry =
    2 + std::size_t(DiskImage::kTracks) * (1 + 8 + 2 + 2 + DiskImage::kNibblesPerTrack + 2);
constexpr std::size_t kMaxPreWriteBytes = 2 + 7 * (1 + 4 + kMaxPreWriteEntry);
}

void appendDiskIIPreWriteSection(Memory& memory, Blob& core)
{
    Blob payload{2, 0};
    for (int slot = 1; slot <= 7; ++slot) {
        const auto* disk = dynamic_cast<const DiskIICard*>(memory.slotBus().peripheral(slot));
        if (!disk) continue;
        Blob entry;
        disk->appendPreWriteRecord(entry);
        if (entry.empty()) continue;
        payload.push_back(uint8_t(slot));
        for (int i = 0; i < 4; ++i) payload.push_back(uint8_t(entry.size() >> (8 * i)));
        payload.insert(payload.end(), entry.begin(), entry.end());
        ++payload[1];
    }
    if (payload[1]) appendSessionCoreSection(core, kPreWriteSection, payload);
}

bool readDiskIIPreWriteSection(const Blob& core, std::array<Blob, 8>& perSlot, std::string& error,
                               int* version)
{
    for (auto& entry : perSlot) entry.clear();
    Blob payload;
    bool found = false;
    if (!findSessionCoreSection(core, kPreWriteSection, kMaxPreWriteBytes, payload, found, error)) return false;
    if (!found) return true;
    const auto refuse = [&] {
        for (auto& entry : perSlot) entry.clear();
        error = "invalid session PREWRITE section"; return false;
    };
    if (payload.size() < 2 || payload[0] < 1 || payload[0] > 2 || payload[1] < 1 || payload[1] > 7)
        return refuse();
    if (version) *version = payload[0];
    std::size_t at = 2;
    int previous = 0;
    for (int i = 0; i < payload[1]; ++i) {
        if (payload.size() - at < 5) return refuse();
        const int slot = payload[at];
        uint32_t length = 0;
        for (int b = 0; b < 4; ++b) length |= uint32_t(payload[at + 1 + std::size_t(b)]) << (8 * b);
        at += 5;
        if (slot <= previous || slot > 7 || length == 0 || length > kMaxPreWriteEntry ||
            payload.size() - at < length) return refuse();
        perSlot[std::size_t(slot)].assign(payload.begin() + std::ptrdiff_t(at),
                                          payload.begin() + std::ptrdiff_t(at + length));
        at += length;
        previous = slot;
    }
    if (at != payload.size()) return refuse();
    return true;
}

// ── SSIPACE: the SSI263s' rate anchors (docs/session-format.md) ─────────────
// u8 version (1), u8 entry count (1-7), then per entry u8 slot (ascending),
// u8 length and the card's replay pacing: its 4-byte tag and five
// little-endian u64 per chip.
namespace {
constexpr char kSpeechPacingSection[] = "SSIPACE";
constexpr std::size_t kSpeechWords = Ssi263::kAnchorWords;
constexpr std::size_t kMaxSpeechEntry = 4 + 8 * 2 * kSpeechWords;   // a Phasor's two chips

// The tag and the chip count of a card with an SSI263; null for any other.
const char* speechPacingTag(const SlotPeripheral* card, std::size_t& chips)
{
    chips = 1;
    if (dynamic_cast<const MockingboardCard*>(card)) return "MBA";
    if (dynamic_cast<const EchoPlusCard*>(card)) return "EPA";
    chips = 2;
    return dynamic_cast<const PhasorCard*>(card) ? "PHA" : nullptr;
}
}

void appendSpeechPacingSection(Memory& memory, Blob& core)
{
    Blob payload{1, 0};
    for (int slot = 1; slot <= 7; ++slot) {
        const auto* card = memory.slotBus().peripheral(slot);
        std::size_t chips = 0;
        if (!card || !speechPacingTag(card, chips)) continue;
        Blob entry;
        card->appendReplayPacing(entry);
        if (entry.empty()) continue;
        payload.push_back(uint8_t(slot));
        payload.push_back(uint8_t(entry.size()));
        payload.insert(payload.end(), entry.begin(), entry.end());
        ++payload[1];
    }
    if (payload[1]) appendSessionCoreSection(core, kSpeechPacingSection, payload);
}

bool readSpeechPacingSection(const Blob& core, Memory& memory, std::array<Blob, 8>& perSlot,
                             std::string& error)
{
    for (auto& entry : perSlot) entry.clear();
    Blob payload;
    bool found = false;
    if (!findSessionCoreSection(core, kSpeechPacingSection, 2 + 7 * (2 + kMaxSpeechEntry),
                                payload, found, error)) return false;
    if (!found) return true;
    const auto refuse = [&] {
        for (auto& entry : perSlot) entry.clear();
        error = "invalid session SSIPACE section"; return false;
    };
    if (payload.size() < 2 || payload[0] != 1 || payload[1] < 1 || payload[1] > 7) return refuse();
    std::size_t at = 2;
    int previous = 0;
    for (int i = 0; i < payload[1]; ++i) {
        if (payload.size() - at < 2) return refuse();
        const int slot = payload[at];
        const std::size_t length = payload[at + 1];
        at += 2;
        if (slot <= previous || slot > 7 || payload.size() - at < length) return refuse();
        std::size_t chips = 0;
        const auto* card = memory.slotBus().peripheral(slot);
        const char* tag = card ? speechPacingTag(card, chips) : nullptr;
        if (!tag || length != 4 + 8 * kSpeechWords * chips ||
            !std::equal(tag, tag + 4, payload.begin() + std::ptrdiff_t(at))) return refuse();
        bool uniform = true;
        for (std::size_t chip = 0; chip < chips; ++chip) {
            uint64_t words[kSpeechWords]{};
            for (std::size_t b = 0; b < 8 * kSpeechWords; ++b)
                words[b / 8] |= uint64_t(payload[at + 4 + 8 * kSpeechWords * chip + b]) << (8 * (b % 8));
            if (!Ssi263::anchorsSane(words)) return refuse();
            uniform = uniform && words[0] == 1;
        }
        if (uniform) return refuse();      // never written
        perSlot[std::size_t(slot)].assign(payload.begin() + std::ptrdiff_t(at),
                                          payload.begin() + std::ptrdiff_t(at + length));
        at += length;
        previous = slot;
    }
    return at == payload.size() ? true : refuse();
}

void applySpeechPacing(Memory& memory, const std::array<Blob, 8>& perSlot)
{
    for (int slot = 1; slot <= 7; ++slot) {
        const auto& entry = perSlot[std::size_t(slot)];
        if (entry.empty()) continue;
        if (auto* card = memory.slotBus().peripheral(slot)) card->loadReplayPacing(entry.data(), entry.size());
    }
}

// ── WSKPOLL: the Workstation Card's interrupt decision (docs/session-format.md)
// u8 version (1), u8 entry count (1-7), then per entry u8 slot (ascending) and
// u8 decision (WorkstationCard::interruptDecision, 1-6). Written only for a card
// that stands right after a CLI, SEI, PLP or one-cycle NOP.
namespace {
constexpr char kCardPollSection[] = "WSKPOLL";

void appendCardPollSection(Memory& memory, Blob& core)
{
    Blob payload{1, 0};
    for (int slot = 1; slot <= 7; ++slot) {
        const auto* card = dynamic_cast<const WorkstationCard*>(memory.slotBus().peripheral(slot));
        const uint8_t decision = card ? card->interruptDecision() : uint8_t{0};
        if (!decision) continue;
        payload.push_back(uint8_t(slot));
        payload.push_back(decision);
        ++payload[1];
    }
    if (payload[1]) appendSessionCoreSection(core, kCardPollSection, payload);
}

// Each slot's decision, 0 for none. A later version is not guessed.
bool readCardPollSection(const Blob& core, Memory& memory, std::array<uint8_t, 8>& perSlot, std::string& error)
{
    perSlot.fill(0);
    Blob payload;
    bool found = false;
    const auto refuse = [&] { perSlot.fill(0); error = "invalid session WSKPOLL section"; return false; };
    if (!findSessionCoreSection(core, kCardPollSection, 4096, payload, found, error)) return refuse();
    if (!found) return true;
    if (payload.empty()) return refuse();
    if (payload[0] != 1) return true;
    if (payload.size() < 4 || payload[1] < 1 || payload[1] > 7 ||
        payload.size() != 2 + 2 * std::size_t(payload[1])) return refuse();
    int previous = 0;
    for (std::size_t at = 2; at < payload.size(); at += 2) {
        const int slot = payload[at];
        const uint8_t decision = payload[at + 1];
        if (slot <= previous || slot > 7 || decision < 1 || decision > 6 || (decision & 3) > 2 ||
            !dynamic_cast<WorkstationCard*>(memory.slotBus().peripheral(slot))) return refuse();
        perSlot[std::size_t(slot)] = decision;
        previous = slot;
    }
    return true;
}
}

// ── D2STEP: a Disk II head step still cancellable (docs/session-format.md) ──
// u8 version (1), u8 entry count (1-7), then per entry u8 slot (ascending) and
// the card's 20 bytes (DiskIICard::appendStepPacing). Written only for a card
// that has some.
namespace {
constexpr char kHeadStepSection[] = "D2STEP";
constexpr std::size_t kHeadStepEntry = 1 + 20;

void appendHeadStepSection(Memory& memory, Blob& core)
{
    Blob payload{1, 0};
    for (int slot = 1; slot <= 7; ++slot) {
        const auto* disk = dynamic_cast<const DiskIICard*>(memory.slotBus().peripheral(slot));
        Blob entry;
        if (disk) disk->appendStepPacing(entry);
        if (entry.empty()) continue;
        payload.push_back(uint8_t(slot));
        payload.insert(payload.end(), entry.begin(), entry.end());
        ++payload[1];
    }
    if (payload[1]) appendSessionCoreSection(core, kHeadStepSection, payload);
}

// Each slot's entry, empty for none; prepareSessionState checks the contents.
// A later version is not guessed: read as not recorded.
bool readHeadStepSection(const Blob& core, Memory& memory, std::array<Blob, 8>& perSlot, std::string& error)
{
    for (auto& entry : perSlot) entry.clear();
    Blob payload;
    bool found = false;
    const auto refuse = [&] { error = "invalid session D2STEP section"; return false; };
    if (!findSessionCoreSection(core, kHeadStepSection, 4096, payload, found, error)) return refuse();
    if (!found) return true;
    if (payload.empty()) return refuse();
    if (payload[0] != 1) return true;
    if (payload.size() < 2 || payload[1] < 1 || payload[1] > 7 ||
        payload.size() != 2 + kHeadStepEntry * std::size_t(payload[1])) return refuse();
    int previous = 0;
    for (std::size_t at = 2; at < payload.size(); at += kHeadStepEntry) {
        const int slot = payload[at];
        if (slot <= previous || slot > 7 ||
            !dynamic_cast<DiskIICard*>(memory.slotBus().peripheral(slot))) return refuse();
        const auto first = payload.begin() + std::ptrdiff_t(at);
        perSlot[std::size_t(slot)].assign(first + 1, first + std::ptrdiff_t(kHeadStepEntry));
        previous = slot;
    }
    return true;
}
}

bool captureSession(SessionArchive& out, M6502& cpu, Memory& memory,
                    uint32_t machineId, std::string& error)
{
    SessionArchive staged;
    staged.machineId = machineId;
    if (!machineId) { error = "session requires a configured machine profile"; return false; }
    if (!configuration(memory, staged.configuration, error)) return false;
    size_t mediaBytes = 0;
    // Slot 0: the //c-class on-board Sony record, or on a slotted machine
    // the //e auxiliary slot — the Premium SoftCard //e (kind 37,
    // SessionCardsCpu.cpp); any other card there is refused by name.
    if (auto* p0 = memory.slotBus().peripheral(0)) {
        if (memory.isIIcClass()) { error = slotZeroRefusal(p0); return false; }
        if (!captureAuxSlotSessionCard(p0, memory.isIIE(), staged.slots[0], error)) return false;
    }
    if (memory.isIIcClass() && !captureSessionSonyMedia(memory, staged.slots[0], mediaBytes, error)) return false;
    for (int slot = 1; slot <= 7; ++slot) {
        auto* card = memory.slotBus().peripheral(slot);
        auto& record = staged.slots[slot];
        if (!describe(card, record, error)) return false;
        if (!card) continue;
        if (auto* disk = dynamic_cast<DiskIICard*>(card)) {
            for (int drive = 0; drive < 2; ++drive)
                mediaBytes += disk->driveImage(drive).sessionStorageBytes();
            if (mediaBytes > 128u * 1024u * 1024u) {
                error = "session media expansion exceeds 128 MiB"; return false;
            }
            if (!disk->appendSessionState(record.state, error)) return false;
        } else if (uint8_t(record.kind) > uint8_t(Card::Clock)) {
            if (!captureIIcSessionDevice(card, record.state, mediaBytes, error)) return false;
        } else card->appendSnapshotState(record.state);
        resetSessionSpeechCursors(record.kind, record.state);
    }
    SnapshotWriter writer(staged.core, machineId);
    captureMachineState(writer, cpu, memory);
    if (!writer.finish()) { error = "session core capture failed"; return false; }
    appendBusClock(memory, staged.core);
    appendDiskIIPreWriteSection(memory, staged.core);
    appendSpeechPacingSection(memory, staged.core);
    appendCardPollSection(memory, staged.core);
    appendHeadStepSection(memory, staged.core);
    if (memory.isIIcClass()) appendSessionSonyFormats(memory, staged.core);
    out = std::move(staged);
    return true;
}

bool restoreSession(const SessionArchive& session, M6502& cpu, Memory& memory,
                    uint32_t machineId, std::string& error, const SessionClock& clock)
{
    Blob config;
    if (session.version < 1 || session.version > 7) {
        error = "unsupported session version"; return false;
    }
    const size_t cardLimit = session.version == 1 ? 1024u * 1024u : kMaxSessionCardBytes;
    if (session.core.size() > 17u * 1024u * 1024u) {
        error = "session core is too large"; return false;
    }
    if (!configuration(memory, config, error)) return false;
    // A //c Plus archive written before its built-in accelerator was modelled
    // (2026-10-21) carries the 4-byte v1 configuration. The accelerator is
    // soldered, so that is the same machine: compare the clock bytes only.
    // Refusing it locked out every older //c Plus session, with an error
    // asking for a configuration nobody can select (bug hunt 2026-10-23).
    const auto& saved = session.configuration;
    const bool sameConfig = saved == config ||
        (memory.isIIcPlus() && saved.size() == 4 && saved[0] == 1 &&
         config.size() == 6 && std::equal(saved.begin() + 1, saved.end(), config.begin() + 1));
    if (!machineId || session.machineId != machineId || !sameConfig) {
        error = "session machine/clock configuration differs; select the matching configuration first";
        return false;
    }
    SlotPeripheral* const p0 = memory.slotBus().peripheral(0);
    if (p0 && memory.isIIcClass()) { error = slotZeroRefusal(p0); return false; }
    std::unique_ptr<SlotPeripheral> auxCard;   // the //e auxiliary slot's, kind 37
    std::array<std::unique_ptr<DiskIICard::SessionRestore>, 8> disks;
    std::array<std::unique_ptr<SlotPeripheral>, 8> devices;
    SessionSonyMedia sonyMedia;
    size_t mediaBytes = 0;
    if (memory.isIIcClass()) {
        if (session.version < 4) { error = "//c sessions require format version 4"; return false; }
        if (!prepareSessionSonyMedia(memory, session.slots[0], sonyMedia, mediaBytes, error, session.version >= 5)) return false;
        if (!readSessionSonyFormats(session.core, sonyMedia, error)) return false;
    } else {
        if (session.version < 7 && session.slots[0].kind != Card::Empty) {
            error = "this card requires session format version 7"; return false;
        }
        if (!prepareAuxSlotSessionCard(p0, memory.isIIE(), session.slots[0], auxCard, error)) return false;
    }
    std::array<Blob, 8> preWrite;
    int preWriteVersion = 2;
    if (!readDiskIIPreWriteSection(session.core, preWrite, error, &preWriteVersion)) return false;
    for (int slot = 1; slot <= 7; ++slot)
        if (!preWrite[std::size_t(slot)].empty() && session.slots[slot].kind != Card::DiskII) {
            error = "invalid session PREWRITE section"; return false;
        }
    std::array<Blob, 8> headStep;
    if (!readHeadStepSection(session.core, memory, headStep, error)) return false;
    for (int slot = 1; slot <= 7; ++slot) {
        auto* card = memory.slotBus().peripheral(slot);
        SessionArchive::Slot live;
        if (!describe(card, live, error)) return false;
        const auto& record = session.slots[slot];
        if (session.version < 7 && uint8_t(record.kind) >= uint8_t(Card::Cffa)) {
            error = "this card requires session format version 7"; return false;
        }
        if (session.version < 6 && record.kind == Card::HardDisk) {
            error = "HDV sessions require format version 6"; return false;
        }
        if (session.version < 4 && uint8_t(record.kind) > uint8_t(Card::Clock)) {
            error = "this device requires session format version 4"; return false;
        }
        if (session.version < 3 && (record.kind == Card::Slinky || record.kind == Card::Clock)) {
            error = "this card requires session format version 3"; return false;
        }
        if (record.state.size() > cardLimit || record.identity.size() > 16384) {
            error = "session card record is too large"; return false;
        }
        if (!sameCardIdentity(live, record) ||
            (record.kind == Card::Empty && !record.state.empty())) {
            error = "session card type/firmware differs in slot " + std::to_string(slot); return false;
        }
        if (!card) continue;
        if (auto* disk = dynamic_cast<DiskIICard*>(card)) {
            disks[slot] = std::make_unique<DiskIICard::SessionRestore>();
            if (!disk->prepareSessionState(record.state.data(), record.state.size(), *disks[slot], error,
                                          session.version >= 2, session.version >= 5,
                                          &preWrite[std::size_t(slot)], preWriteVersion,
                                          &headStep[std::size_t(slot)]))
                return false;
            for (const auto& media : disks[slot]->media) mediaBytes += media->sessionStorageBytes();
            if (mediaBytes > 128u * 1024u * 1024u) {
                error = "session media expansion exceeds 128 MiB"; return false;
            }
        } else if (uint8_t(record.kind) > uint8_t(Card::Clock)) {
            if (!prepareIIcSessionDevice(card, record, slot, devices[slot], mediaBytes, error, session.version >= 5,
                                         session.version >= 6, clock.machineHz)) return false;
        } else {
            if (record.kind == Card::Clock && !safeClockState(record.state)) {
                error = "invalid session clock state"; return false;
            }
            if (record.kind != Card::SnesMax && record.kind != Card::Slinky &&
                record.kind != Card::Clock &&
                !safeMockingboardState(record.state, record.kind == Card::SoundII,
                                       !record.identity.empty() && record.identity.front() == 2,
                                       !record.identity.empty() && record.identity.front() == 3)) {
                error = "invalid session Mockingboard register/timer state"; return false;
            }
            // A detached device validates the exact current wire format.
            // Require a canonical round trip so silent loader refusals and
            // clamped/partial/foreign blobs cannot enter a live session.
            std::unique_ptr<SlotPeripheral> validator;
            if (record.kind == Card::SnesMax) validator = std::make_unique<SnesMaxCard>(slot);
            else if (record.kind == Card::Slinky) validator = std::make_unique<SlinkyCard>(slot);
            else if (record.kind == Card::Clock) validator = std::make_unique<ClockCard>(slot);
            else validator = std::make_unique<MockingboardCard>(slot,
                record.kind == Card::SoundII ? MockingboardCard::Variant::SoundII
                : (!record.identity.empty() && record.identity.front() == 3) ? MockingboardCard::Variant::SoundI
                : (record.identity.empty() || record.identity == Blob{0, 1}) ? MockingboardCard::Variant::AC
                                             : MockingboardCard::Variant::MegaAudio);
            const double hz = pom2VideoTiming(memory.videoStandard()).cpuClockHz;
            validator->setCpuClock(hz); validator->setStandardClock(hz);
            validator->loadSnapshotState(record.state.data(), record.state.size());
            Blob canonical;
            validator->appendSnapshotState(canonical);
            if (canonical != record.state) { error = "invalid session card state in slot " + std::to_string(slot); return false; }
            if (record.kind == Card::SoundII) devices[slot] = std::move(validator);
        }
        if (record.kind == Card::SoundII || record.kind == Card::EchoPlus || record.kind == Card::Phasor) {
            Blob portable = record.state;
            resetSessionSpeechCursors(record.kind, portable);
            devices[slot]->loadSnapshotState(portable.data(), portable.size());
        }
    }
    SnapshotReader core(session.core.data(), session.core.size());
    if (!core.good() || core.machineId() != machineId) {
        error = "invalid or mismatched session core"; return false;
    }
    bool haveEnv = false;
    std::string name;
    uint32_t len;
    while (core.nextSection(name, len)) {
        if (name == "ENV") haveEnv = true;
        core.skipCurrentSection();
    }
    if (!haveEnv || !core.good()) { error = "session core lacks valid environment metadata"; return false; }
    BusClock busClock;
    if (!readBusClock(session.core, busClock, error)) return false;
    std::array<Blob, 8> speechPacing;
    if (!readSpeechPacingSection(session.core, memory, speechPacing, error)) return false;
    std::array<uint8_t, 8> cardPoll{};
    if (!readCardPollSection(session.core, memory, cardPoll, error)) return false;
    // Core preflight is the final fallible step. All card/media payloads
    // above are validated and prepared; no host-backed card is admitted.
    SnapshotReader reader(session.core.data(), session.core.size());
    const auto result = restoreMachineState(reader, cpu, memory);
    if (!result.ok) { error = result.error; return false; }
    // Nothing refuses from here on: the cards go on the saved clock, then
    // take their records (SessionClock).
    if (clock.apply) clock.apply();
    applySessionSonyMedia(memory, sonyMedia);
    if (auxCard) applyCpuSessionCard(p0, auxCard.get());
    for (int slot = 1; slot <= 7; ++slot) {
        auto* card = memory.slotBus().peripheral(slot);
        if (!card) continue;
        if (disks[slot]) static_cast<DiskIICard*>(card)->applySessionState(std::move(*disks[slot]));
        else if (devices[slot]) applyIIcSessionDevice(card, devices[slot].get());
        else {
            const auto& state = session.slots[slot].state;
            card->loadSnapshotState(state.data(), state.size());
        }
    }
    applySpeechPacing(memory, speechPacing);
    for (int slot = 1; slot <= 7; ++slot)
        if (cardPoll[std::size_t(slot)])
            static_cast<WorkstationCard*>(memory.slotBus().peripheral(slot))
                ->setInterruptDecision(cardPoll[std::size_t(slot)]);
    // Last, over whatever the cards' own loads left (Pom2Core_Snapshot.cpp
    // does the same). A divider at ratio 1 keeps none (SlotBusClock::
    // setFraction): `clock.apply` has put the saved clock back first.
    for (int slot = 0; slot < SlotBus::kSlotCount; ++slot)
        if (auto* card = memory.slotBus().peripheral(slot))
            card->setBusClockFraction(busClock.fractions[std::size_t(slot)]);
    return true;
}

double sessionClockMultiplier(const SessionArchive& session)
{
    BusClock busClock;
    std::string ignored;   // a malformed section: restoreSession refuses it
    return readBusClock(session.core, busClock, ignored) ? busClock.multiplier : 1.0;
}
}
