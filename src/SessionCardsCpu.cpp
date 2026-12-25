// POM2 — GPL-3.0-or-later
// SessionCardsCpu — session records of kinds 33-41 and 46 (SessionCardsCpu.h,
// docs/session-format.md § Version 7 device records).
//
// Where each card's processor stands when a session is captured. A capture
// runs under `stateMutex`, between two of the worker's CPU slices, so the
// 6502 is at an instruction boundary and so is every card processor: each
// one runs whole instructions inside a call (`Z80::step`, `M6502::run`) and
// keeps between calls only what its loop carries — which is what the session
// form adds to the rewind blob:
//   * SoftCard (33): the Z80 owns the bus or not (`enabled_`, the DMA line),
//     the odd T-state carried between instructions (`tCarry_`, in the blob)
//     and the fraction of an accelerated cycle owed (`busCarry_`, added).
//   * SoftCard II (34), Applicard (36), Premium SoftCard (37): a 6 MHz Z80
//     paced against the elapsed CPU cycles; it ends every advance owing a
//     fraction of its last instruction (`tOwed_`, added). The SoftCard II's
//     boot-mode replay buffer (an instruction undone while the 6502 had not
//     fed its next byte) is in its blob.
//   * ALS CP/M Card (35): bus master as the SoftCard, timed in Apple bus
//     cycles with the Z80's position inside the current one (`busPos_`) and
//     the accelerated carry (`busCarry_`), both added; its tick deadline is
//     an absolute cycle, in the blob, and survives the load's time jump
//     (AlsCpmCard::onTimeJump).
//   * Workstation Card (38): its 65C02's registers and halt latch are in the
//     blob; added are the debt against the next slice (`cpuDebt_`), the host
//     → card clock remainder (`cardAcc_`) and the card bus's cycle counter.
// Every absolute stamp a card keeps (the ALS deadline, the Liron's IWM and
// card clock) is in the machine's CPU-cycle timebase, and the session
// restores that counter as saved, so none needs rebasing.

#include "SessionCardsCpu.h"

#include "AlsCpmCard.h"
#include "ApplicardCard.h"
#include "Block512Backing.h"
#include "Ccs7710Card.h"
#include "Dan2Card.h"
#include "scsi/AppleScsiCard.h"
#include "Disk35Image.h"
#include "EmulationController.h"
#include "LironCard.h"
#include "Memory.h"
#include "PremiumSoftCard.h"
#include "SessionIO.h"
#include "SessionMediaBudget.h"
#include "SessionSnapshot.h"
#include "SoftCardIICard.h"
#include "SoftCardZ80.h"
#include "Sony35Drive.h"
#include "WorkstationCard.h"
#include "Z80StateBlob.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace pom2 {
namespace {
/// A pending WRITE whose medium is in none of the bays: it will be refused.
constexpr uint64_t kMediumLeft = std::numeric_limits<uint64_t>::max();
}

// ── LironCard's session members ──────────────────────────────────────────

bool LironCard::installRom(const std::vector<uint8_t>& bytes)
{
    if (bytes.size() != 4096) return false;   // the dump's size (LironCard.cpp kRomBytes)
    rom_ = bytes;
    romLoaded_ = true;
    lastError_.clear();
    return true;
}

void LironCard::appendSessionRuntime(std::vector<uint8_t>& out) const
{
    const std::size_t start = out.size();
    appendSnapshotState(out);
    // LIR2: magic, u32 IWM length, the IWM, then the bus blob, whose LAST
    // eight bytes are the pending WRITE's medium (SmartPortBusDevice.h).
    std::vector<uint8_t> iwmBlob, busBlob;
    iwm_.appendSnapshotState(iwmBlob);
    bus_.appendSnapshotState(busBlob);
    const std::size_t at = start + 8 + iwmBlob.size() + busBlob.size() - 8;
    uint64_t marker = 0;
    if (const uint64_t id = bus_.pendingMediaIdentity()) {
        marker = kMediumLeft;
        for (int bay = 0; bay < kMaxUnits; ++bay)
            if (busUnits_[static_cast<std::size_t>(bay)].loadedIdentity() == id) {
                marker = static_cast<uint64_t>(bay) + 1;
                break;
            }
    }
    for (int k = 0; k < 8; ++k)
        out[at + static_cast<std::size_t>(k)] = static_cast<uint8_t>(marker >> (8 * k));
}

bool LironCard::loadSessionRuntime(const std::vector<uint8_t>& runtime)
{
    if (runtime.size() < 8 || (std::memcmp(runtime.data(), "LIR2", 4) != 0 &&
                               std::memcmp(runtime.data(), "LIR3", 4) != 0)) return false;
    loadSnapshotState(runtime.data(), runtime.size());
    // The bay marker back to the mount id of the medium now in that bay, so
    // a disk swapped there later still fails the WRITE (pom2::mountSessionDrive).
    const uint64_t marker = bus_.pendingMediaIdentity();
    if (marker == 0 || marker == kMediumLeft) return true;
    if (marker > static_cast<uint64_t>(kMaxUnits)) return false;
    const uint64_t id = busUnits_[static_cast<std::size_t>(marker - 1)].loadedIdentity();
    if (!id) return false;
    bus_.setPendingMediaIdentity(id);
    return true;
}

uint16_t LironCard::sessionUnidiskMask() const
{
    uint16_t mask = 0;
    for (int bay = 0; bay < kMaxUnits; ++bay)
        if (busUnits_[static_cast<std::size_t>(bay)].lastWasUnidisk()) mask = static_cast<uint16_t>(mask | (1u << bay));
    return mask;
}

void LironCard::setSessionUnidiskMask(uint16_t mask)
{
    for (int bay = 0; bay < kMaxUnits; ++bay)
        busUnits_[static_cast<std::size_t>(bay)].setLastWasUnidisk(((mask >> bay) & 1u) != 0);
}

namespace {
using Card = SessionArchive::Card;
using Blob = std::vector<uint8_t>;
constexpr std::size_t kMediaBudget = 128u << 20;

void putF64(Blob& out, double v)
{
    uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof bits);
    byteio::putU64(out, bits);
}
uint64_t getU64(sessionio::Reader& r)
{
    const uint64_t low = r.u32();
    return low | (static_cast<uint64_t>(r.u32()) << 32);
}
double getF64(sessionio::Reader& r)
{
    const uint64_t bits = getU64(r);
    double v = 0.0;
    std::memcpy(&v, &bits, sizeof v);
    return v;
}
uint16_t getU16(sessionio::Reader& r)
{
    const uint16_t low = r.u8();
    return static_cast<uint16_t>(low | (r.u8() << 8));
}

bool budget(std::size_t& total, std::size_t add, std::string& error)
{
    total += add;
    if (total <= kMediaBudget) return true;
    error = "session media expansion exceeds 128 MiB"; return false;
}
// A block record counted from its header BEFORE its loader allocates the
// image (SessionMediaBudget.h): counted after, a 14-byte sparse record
// allocated 32 MiB past the 128 MiB cap before it was refused (bug hunt
// 2026-12-22). 64-bit, so a crafted block count cannot wrap the sum.
bool budgetBlocksBefore(std::size_t& total, const Blob& media, std::string& error)
{
    const uint64_t add = sessionBlockMediaBytes(media);
    if (total <= kMediaBudget && add <= uint64_t(kMediaBudget - total)) { total += std::size_t(add); return true; }
    error = "session media expansion exceeds 128 MiB"; return false;
}

// The Z80 register file inside a card blob (Z80StateBlob.h): interrupt mode
// 0-2 and a prefix that is IX or IY; every bit of the flag byte is assigned
// (bit 7, the Q register, since 2026-12-24). Every loader
// takes any byte there, and a round trip cannot see a wild IM.
bool z80Sane(const Blob& b, std::size_t at)
{
    if (b.size() < at + kZ80StateBlobBytes) return false;
    return b[at + 18] <= 2 && b[at + 21] <= 2;
}
// A Z80 paced against the CPU clock ends every advance owing at most its
// last instruction (23 T-states for the longest): the debt is in (-64, 0].
bool debtSane(double t) { return std::isfinite(t) && t <= 0.0 && t > -64.0; }
bool fraction(double v) { return std::isfinite(v) && v >= 0.0 && v < 1.0; }

std::string unsupported(SlotPeripheral* card)
{
    return "sessions do not support card: " + std::string(card->name());
}

// Fixed sizes of the rewind blobs the session carries whole.
constexpr std::size_t kSoftCardBlob  = 4 + 1 + kZ80StateBlobBytes;          // SFZ2
constexpr std::size_t kAlsBlob       = 4 + 1 + kZ80StateBlobBytes + 8 + 0x10000;
constexpr std::size_t kApplicardBlob = 4 + 3 + kZ80StateBlobBytes + 0x10000;
constexpr std::size_t kPremiumBlob   = 4 + 2 + kZ80StateBlobBytes + 0x400;
constexpr std::size_t kSoftCard2Base = 4 + 3 + kZ80StateBlobBytes + 1 + 0x10000;   // + replay
static_assert(kSoftCardBlob == 37, "SFZ2 is 37 bytes (SoftCardZ80.cpp)");

std::unique_ptr<SlotPeripheral> build(const SessionArchive::Slot& r, int slot, std::string& error)
{
    const auto& id = r.identity;
    const bool v1 = !id.empty() && id[0] == 1;
    switch (r.kind) {
    case Card::SoftCardZ80:
        if (v1 && id.size() == 1) return std::make_unique<SoftCardZ80>();
        break;
    case Card::SoftCardII:
        if (v1 && id.size() == 1) return std::make_unique<SoftCardIICard>();
        break;
    case Card::AlsCpm:
        if (v1 && id.size() == 1) return std::make_unique<AlsCpmCard>();
        break;
    case Card::Applicard: {
        if (!v1 || id.size() != 1 + ApplicardCard::kRomBytes) break;
        auto card = std::make_unique<ApplicardCard>();
        if (card->loadRom(Blob(id.begin() + 1, id.end()))) return card;
        break;
    }
    case Card::PremiumSoftCard:
        if (v1 && id.size() == 1 && slot == PremiumSoftCard::kAuxSlot) return std::make_unique<PremiumSoftCard>();
        break;
    case Card::Workstation: {
        // The 64 KiB dump rides at the head of the STATE: an identity holds
        // 16 KiB. prepareCpuSessionCard compares it with the live card's.
        if (!v1 || id.size() != 1) break;
        sessionio::Reader rd(r.state.data(), r.state.size());
        Blob rom;
        if (!rd.blob(rom, WorkstationCard::kRomBytes) || rom.size() != WorkstationCard::kRomBytes) break;
        auto card = std::make_unique<WorkstationCard>(slot);
        if (card->installRom(std::move(rom))) return card;
        break;
    }
    case Card::Liron: {
        // 1, unit count (2-14, even: LironCard::setUnitCount's rule), the bus
        // responder switch, then the 4 KB dump.
        if (!v1 || id.size() != 3 + 4096 || id[1] < 2 || id[1] > LironCard::kMaxUnits ||
            (id[1] & 1) || id[2] > 1) break;
        auto card = std::make_unique<LironCard>(slot);
        if (!card->installRom(Blob(id.begin() + 3, id.end()))) break;
        card->setUnitCount(id[1]);
        card->setBusResponderEnabled(id[2] != 0);
        return card;
    }
    case Card::ScsiRevC: {
        std::array<uint8_t, 16384> rom{};
        if (id.size() != rom.size()) break;
        std::copy(id.begin(), id.end(), rom.begin());
        return std::make_unique<scsi::AppleScsiCard>(rom);
    }
    case Card::Dan2: {
        // 1, EPROM flag, the 512-byte EPROM when set; POM2's page is rebuilt
        // from the slot, as the card builds it.
        if (!v1 || id.size() < 2 || id[1] > 1 || id.size() != 2 + (id[1] ? 512u : 0u)) break;
        auto card = std::make_unique<Dan2Card>(slot);
        if (id[1] && !card->loadEprom(Blob(id.begin() + 2, id.end()))) break;
        return card;
    }
    case Card::Ccs7710: {
        // 1, PROM flag, the page the two nibble PROMs make (high nibble from
        // 7710-03H, low from 7710-03L) when set; POM2's page otherwise.
        if (!v1 || id.size() < 2 || id[1] > 1 || id.size() != 2 + (id[1] ? 256u : 0u)) break;
        auto card = std::make_unique<Ccs7710Card>(slot);
        if (id[1]) {
            Blob hi(256), lo(256);
            for (std::size_t i = 0; i < 256; ++i) {
                hi[i] = static_cast<uint8_t>(id[2 + i] >> 4);
                lo[i] = static_cast<uint8_t>(id[2 + i] & 0x0F);
            }
            if (!card->loadProms(hi, lo)) break;
        }
        return card;
    }
    default: break;
    }
    error = "invalid session expansion card identity"; return {};
}

// The Liron's state: blob(R) then, for each bay R marks loaded, that bay's
// medium (a `D35`/`DMS` 3.5" record or a `BMS` block record). R = blob(LIR2
// runtime) + u16 UniDisk mask + blob(SWS drive 0) + blob(SWS drive 1) + 14
// bay tags (0 empty, 1 3.5", 2 hard disk) + 14 bytes of the write-back
// opt-in each bay keeps for the kind it does NOT hold (bit 0 its empty 3.5"
// image, bit 1 its empty hard disk; 0 for a loaded one, whose record carries
// its own). A bay keeps that opt-in empty (LironCard::setBayWriteBack sets
// both kinds before the file decides), and the EMPTY 3.5" image behind a
// Sony mechanism decides its write-protect sense (Sony35Drive::
// isWriteProtected, an unloaded image answering !writeBackEnabled_), which
// the LIR2 mechanism blob carries. Left to the process default, a bay whose
// opt-in differed from it (POM2_MEDIA_WRITE_DEFAULT, a settings restore)
// came back with the other sense and its own session refused to load.
uint8_t emptyOptIn(const LironCard& card, int bay)
{
    const Disk35Image& image = card.sessionImage(bay);
    const Block512Backing& blocks = card.sessionBlocks(bay);
    return uint8_t((!image.isLoaded() && image.isWriteBackEnabled() ? 1 : 0) |
                   (!blocks.isLoaded() && blocks.isWriteBackEnabled() ? 2 : 0));
}
bool appendLiron(LironCard& card, Blob& out, std::size_t& mediaBytes, std::string& error, bool withMedia)
{
    if (withMedia)
        for (int bay = 0; bay < LironCard::kMaxUnits; ++bay)
            if (card.guestDoorOpen(bay, card.bayMediaIdentity(bay))) {
                error = "the Liron card in slot " + std::to_string(card.slot()) +
                        " holds a disk the guest ejected and the host has not taken out yet: "
                        "wait for it to leave the drive, then save";
                return false;
            }
    Blob r, runtime;
    card.appendSessionRuntime(runtime);
    sessionio::blob(r, runtime);
    byteio::putU16(r, card.sessionUnidiskMask());
    for (int d = 0; d < LironCard::kDrives; ++d) {
        Blob sws;
        card.sessionDrive(d).appendSessionWriteState(sws);
        sessionio::blob(r, sws);
    }
    for (int bay = 0; bay < LironCard::kMaxUnits; ++bay)
        r.push_back(card.sessionBlocks(bay).isLoaded() ? 2 : card.sessionImage(bay).isLoaded() ? 1 : 0);
    for (int bay = 0; bay < LironCard::kMaxUnits; ++bay) r.push_back(emptyOptIn(card, bay));
    sessionio::blob(out, r);
    if (!withMedia) return true;
    for (int bay = 0; bay < LironCard::kMaxUnits; ++bay) {
        const Block512Backing& blocks = card.sessionBlocks(bay);
        const Disk35Image& image = card.sessionImage(bay);
        Blob media;
        if (blocks.isLoaded()) {
            if (!budget(mediaBytes, blocks.blockCount() * Block512Backing::kBlockBytes, error) ||
                !blocks.appendSessionMedia(media, error)) return false;
        } else if (image.isLoaded()) {
            if (!budget(mediaBytes, image.sessionStorageBytes(), error) ||
                !image.appendSessionMedia(media, error)) return false;
        } else continue;
        sessionio::blob(out, media);
    }
    return true;
}

// The session form of every kind (docs/session-format.md). `withMedia`
// false: everything but the media records — the part a canonical round trip
// must reproduce (a restored medium may legitimately encode differently, so
// the media are validated by their own decoders instead).
bool appendState(SlotPeripheral& card, Blob& out, std::size_t& mediaBytes, std::string& error,
                 bool withMedia)
{
    Blob runtime;
    if (auto* sc = dynamic_cast<SoftCardZ80*>(&card)) {
        sc->appendSnapshotState(runtime); sessionio::blob(out, runtime);
        putF64(out, sc->sessionBusCarry());
        return true;
    }
    if (auto* s2 = dynamic_cast<SoftCardIICard*>(&card)) {
        s2->appendSnapshotState(runtime); sessionio::blob(out, runtime);
        putF64(out, s2->sessionTOwed());
        return true;
    }
    if (auto* als = dynamic_cast<AlsCpmCard*>(&card)) {
        als->appendSnapshotState(runtime); sessionio::blob(out, runtime);
        putF64(out, als->sessionBusPos());
        putF64(out, als->sessionBusCarry());
        return true;
    }
    if (auto* apc = dynamic_cast<ApplicardCard*>(&card)) {
        apc->appendSnapshotState(runtime); sessionio::blob(out, runtime);
        putF64(out, apc->sessionTOwed());
        return true;
    }
    if (auto* psc = dynamic_cast<PremiumSoftCard*>(&card)) {
        // The other 63 KB of the Z80's memory IS the machine's aux RAM: it
        // travels once, in the core's MEX section.
        psc->appendSnapshotState(runtime); sessionio::blob(out, runtime);
        putF64(out, psc->sessionTOwed());
        return true;
    }
    if (auto* ws = dynamic_cast<WorkstationCard*>(&card)) {
        sessionio::blob(out, ws->rom());
        ws->appendSnapshotState(runtime); sessionio::blob(out, runtime);
        const auto pacing = ws->sessionPacing();
        byteio::putU32(out, static_cast<uint32_t>(pacing.cpuDebt));
        byteio::putU64(out, pacing.cardAcc);
        byteio::putU64(out, pacing.cardCycles);
        return true;
    }
    if (auto* liron = dynamic_cast<LironCard*>(&card)) return appendLiron(*liron, out, mediaBytes, error, withMedia);
    if (dynamic_cast<Dan2Card*>(&card) || dynamic_cast<scsi::AppleScsiCard*>(&card)) {
        card.appendSnapshotState(runtime); sessionio::blob(out, runtime);
        if (!withMedia) return true;
        const auto bays = card.blockBackings();
        for (int bay = 0; bay < 2; ++bay) {
            Blob media;
            Block512Backing& b = *bays[bay];
            if (!budget(mediaBytes, b.blockCount() * Block512Backing::kBlockBytes, error) ||
                !b.appendSessionMedia(media, error)) return false;
            sessionio::blob(out, media);
        }
        return true;
    }
    if (auto* ccs = dynamic_cast<Ccs7710Card*>(&card)) {
        // C771: magic, control, RDR, flags (RDRF, overrun), u16 queue length,
        // the queue. The queue is the far end's bytes not yet in the receive
        // register — the cable's, not the chip's. The cable is unplugged at
        // restore (the printer cards' rule), so none of them arrives: the
        // record keeps the 6850 and an empty line. POM2's card ties /DCD and
        // /CTS low and keeps them so. [B] The 7710 manual § 5.2 pp. 26-27 +
        // schematic A.3 and the SN75154 data sheet (SLLS083B) read the other
        // way: fail-safe receivers on DTR/RTS put both HIGH with the cable
        // pulled, and /CTS high stops TDRE. A known departure, not modelled:
        // a restored guest that prints goes on, where the real one would wait
        // for the cable (the 7710A manual's words are in Ccs7710Card.h).
        ccs->appendSnapshotState(runtime);
        runtime.resize(9);
        runtime[7] = runtime[8] = 0;
        sessionio::blob(out, runtime);
        return true;
    }
    error = unsupported(&card); return false;
}

// Loads the full session form into `card` — a freshly built validator, or the
// live card at apply time. `live`, when given, is the card the validator's
// result will replace: its media must be replaceable.
bool loadState(SlotPeripheral& card, const Blob& state, SlotPeripheral* live,
               std::size_t& mediaBytes, std::string& error)
{
    sessionio::Reader r(state.data(), state.size());
    Blob runtime;
    auto bad = [&](const char* what) { error = std::string("invalid session ") + what; return false; };
    if (auto* sc = dynamic_cast<SoftCardZ80*>(&card)) {
        if (!r.blob(runtime, 64) || runtime.size() != kSoftCardBlob ||
            std::memcmp(runtime.data(), "SFZ2", 4) != 0 || !z80Sane(runtime, 5)) return bad("SoftCard state");
        const double carry = getF64(r);
        if (!r.done() || !fraction(carry)) return bad("SoftCard bus carry");
        sc->loadSnapshotState(runtime.data(), runtime.size());
        sc->setSessionBusCarry(carry);
        return true;
    }
    if (auto* s2 = dynamic_cast<SoftCardIICard*>(&card)) {
        if (!r.blob(runtime, kSoftCard2Base + 8) || runtime.size() < kSoftCard2Base ||
            std::memcmp(runtime.data(), "SC2a", 4) != 0 || !z80Sane(runtime, 7) ||
            runtime[7 + kZ80StateBlobBytes] > 8 ||
            runtime.size() != kSoftCard2Base + runtime[7 + kZ80StateBlobBytes]) return bad("SoftCard II state");
        const double owed = getF64(r);
        if (!r.done() || !debtSane(owed)) return bad("SoftCard II Z80 timing");
        s2->loadSnapshotState(runtime.data(), runtime.size());
        s2->setSessionTOwed(owed);
        return true;
    }
    if (auto* als = dynamic_cast<AlsCpmCard*>(&card)) {
        if (!r.blob(runtime, kAlsBlob) || runtime.size() != kAlsBlob ||
            std::memcmp(runtime.data(), "ALS1", 4) != 0 || !z80Sane(runtime, 5) ||
            runtime[5 + kZ80StateBlobBytes + 7] >= 0x40) return bad("ALS CP/M Card state");   // tick < 2^62
        const double pos = getF64(r), carry = getF64(r);
        if (!r.done() || !fraction(pos) || !fraction(carry)) return bad("ALS CP/M Card bus phase");
        als->loadSnapshotState(runtime.data(), runtime.size());
        als->setSessionBusPhase(pos, carry);
        return true;
    }
    if (auto* apc = dynamic_cast<ApplicardCard*>(&card)) {
        if (!r.blob(runtime, kApplicardBlob) || runtime.size() != kApplicardBlob ||
            std::memcmp(runtime.data(), "APC1", 4) != 0 || !z80Sane(runtime, 7)) return bad("Applicard state");
        const double owed = getF64(r);
        if (!r.done() || !debtSane(owed)) return bad("Applicard Z80 timing");
        apc->loadSnapshotState(runtime.data(), runtime.size());
        apc->setSessionTOwed(owed);
        return true;
    }
    if (auto* psc = dynamic_cast<PremiumSoftCard*>(&card)) {
        if (!r.blob(runtime, kPremiumBlob) || runtime.size() != kPremiumBlob ||
            std::memcmp(runtime.data(), "PSC1", 4) != 0 || runtime[5] > 3 || !z80Sane(runtime, 6))
            return bad("Premium SoftCard state");
        const double owed = getF64(r);
        if (!r.done() || !debtSane(owed)) return bad("Premium SoftCard Z80 timing");
        psc->loadSnapshotState(runtime.data(), runtime.size());
        psc->setSessionTOwed(owed);
        return true;
    }
    if (auto* ws = dynamic_cast<WorkstationCard*>(&card)) {
        Blob rom;
        if (!r.blob(rom, WorkstationCard::kRomBytes) || rom != ws->rom() ||
            !r.blob(runtime, WorkstationCard::kRamBytes + 4096) ||
            runtime.size() < 5 || runtime[4] != 2) return bad("Workstation Card state");
        const uint32_t debt = r.u32();
        const uint64_t acc = getU64(r), cycles = getU64(r);
        if (!r.done() || debt > static_cast<uint32_t>(WorkstationCard::kMaxCpuDebt) ||
            acc >= ws->cpuClockHz() || cycles >= (uint64_t(1) << 62))
            return bad("Workstation Card pacing");
        ws->loadSnapshotState(runtime.data(), runtime.size());
        ws->setSessionPacing({ static_cast<int>(debt), acc, cycles });
        return true;
    }
    if (auto* liron = dynamic_cast<LironCard*>(&card)) {
        auto* liveLiron = dynamic_cast<LironCard*>(live);
        Blob part, sws[LironCard::kDrives];
        if (!r.blob(part, 8u << 20)) return bad("Liron state");
        sessionio::Reader q(part.data(), part.size());
        if (!q.blob(runtime, 4u << 20)) return bad("Liron runtime");
        const uint16_t unidisk = getU16(q);
        for (auto& w : sws) if (!q.blob(w, (1u << 20) + 64)) return bad("Liron Sony write state");
        uint8_t tags[LironCard::kMaxUnits] = {}, optIn[LironCard::kMaxUnits] = {};
        for (auto& t : tags) t = q.u8();
        for (auto& o : optIn) o = q.u8();
        if (!q.done() || (unidisk >> LironCard::kMaxUnits) != 0) return bad("Liron state");
        for (int bay = 0; bay < LironCard::kMaxUnits; ++bay) {
            if (tags[bay] > 2) return bad("Liron bay");
            if (liveLiron) {
                const Disk35Image& li = liveLiron->sessionImage(bay);
                const Block512Backing& lb = liveLiron->sessionBlocks(bay);
                if ((li.isLoaded() && !li.sessionReplaceable()) || (lb.isLoaded() && !lb.sessionReplaceable())) {
                    error = "Liron medium has pending writes"; return false;
                }
            }
            if (!tags[bay]) continue;
            Blob media;
            if (!r.blob(media, kMaxSessionCardBytes)) return bad("Liron media length");
            if (tags[bay] == 1) {
                Disk35Image& image = liron->sessionImage(bay);
                if (!image.loadSessionMedia(media.data(), media.size(), error, true) ||
                    !budget(mediaBytes, image.sessionStorageBytes(), error)) return false;
                if (!image.isLoaded()) return bad("Liron 3.5-inch medium");
            } else {
                Block512Backing& blocks = liron->sessionBlocks(bay);
                if (!budgetBlocksBefore(mediaBytes, media, error) ||
                    !blocks.loadSessionMedia(media.data(), media.size(), error)) return false;
                if (!blocks.isLoaded()) return bad("Liron hard-disk medium");
            }
        }
        if (!r.done()) return bad("Liron state");
        // The mechanisms come with the runtime; the cache they built over the
        // old media goes, then the write in progress over the new ones.
        // The empty kinds' opt-in before the runtime: the mechanisms' sense
        // reads it. A loaded kind keeps what its own record said.
        for (int bay = 0; bay < LironCard::kMaxUnits; ++bay) {
            Disk35Image& image = liron->sessionImage(bay);
            Block512Backing& blocks = liron->sessionBlocks(bay);
            if (optIn[bay] > 3 || (image.isLoaded() && (optIn[bay] & 1)) ||
                (blocks.isLoaded() && (optIn[bay] & 2))) return bad("Liron bay write-back opt-in");
            if (!image.isLoaded()) image.setWriteBackEnabled((optIn[bay] & 1) != 0);
            if (!blocks.isLoaded()) blocks.setWriteBackEnabled((optIn[bay] & 2) != 0);
        }
        if (!liron->loadSessionRuntime(runtime)) return bad("Liron pending write");
        for (int d = 0; d < LironCard::kDrives; ++d) {
            Sony35Drive& drive = liron->sessionDrive(d);
            drive.invalidateSessionCache();
            if (!drive.loadSessionWriteState(sws[d].data(), sws[d].size())) return bad("Liron Sony write state");
        }
        liron->setSessionUnidiskMask(unidisk);
        return true;
    }
    if (dynamic_cast<Dan2Card*>(&card) || dynamic_cast<scsi::AppleScsiCard*>(&card)) {
        auto* scsiCard = dynamic_cast<scsi::AppleScsiCard*>(&card);
        if (!r.blob(runtime, scsiCard ? kMaxSessionCardBytes : 4096) ||
            (!scsiCard && (runtime.size() < 4 || std::memcmp(runtime.data(), "DAN1", 4) != 0)))
            return bad("block card state");
        const auto bays = card.blockBackings();
        const auto liveBays = live ? live->blockBackings() : std::vector<Block512Backing*>{};
        for (size_t bay = 0; bay < bays.size(); ++bay) {
            Blob media;
            if (bay < liveBays.size() && !liveBays[bay]->sessionReplaceable()) {
                error = "block medium has pending host writes"; return false;
            }
            auto& b = *bays[bay];
            if (!r.blob(media, kMaxSessionCardBytes) || !budgetBlocksBefore(mediaBytes, media, error) ||
                !b.loadSessionMedia(media.data(), media.size(), error))
                return false;
        }
        if (!r.done()) return bad("block card state");
        if (scsiCard) return scsiCard->restoreRuntime(runtime.data(), runtime.size()) || bad("SCSI state");
        return static_cast<Dan2Card&>(card).restoreRuntime(runtime.data(), runtime.size()) ||
               bad("DAN ][ state");
    }
    if (auto* ccs = dynamic_cast<Ccs7710Card*>(&card)) {
        if (!r.blob(runtime, 64) || !r.done() || runtime.size() != 9 ||
            std::memcmp(runtime.data(), "C771", 4) != 0 || runtime[6] > 3 ||
            runtime[7] != 0 || runtime[8] != 0) return bad("CCS 7710 state");
        ccs->loadSnapshotState(runtime.data(), runtime.size());
        return true;
    }
    error = unsupported(&card); return false;
}

// What a canonical round trip must reproduce: the whole state, or for the
// three media cards (Liron, DAN ][, SCSI) its first length-prefixed part (everything but media).
Blob comparablePart(const SessionArchive::Slot& r)
{
    if (r.kind != Card::Liron && r.kind != Card::Dan2 && r.kind != Card::ScsiRevC) return r.state;
    sessionio::Reader rd(r.state.data(), r.state.size());
    Blob first;
    if (!rd.blob(first, kMaxSessionCardBytes)) return {};
    return Blob(r.state.begin(), r.state.begin() + static_cast<std::ptrdiff_t>(4 + first.size()));
}
} // namespace

bool isCpuSessionKind(SessionArchive::Card kind)
{
    return kind == Card::ScsiRevC || (uint8_t(kind) >= uint8_t(Card::SoftCardZ80) && uint8_t(kind) <= uint8_t(Card::Ccs7710));
}

bool isCpuSessionCard(const SlotPeripheral* card)
{
    return dynamic_cast<const scsi::AppleScsiCard*>(card) || dynamic_cast<const SoftCardZ80*>(card) || dynamic_cast<const SoftCardIICard*>(card) ||
           dynamic_cast<const AlsCpmCard*>(card) || dynamic_cast<const ApplicardCard*>(card) ||
           dynamic_cast<const PremiumSoftCard*>(card) || dynamic_cast<const WorkstationCard*>(card) ||
           dynamic_cast<const LironCard*>(card) || dynamic_cast<const Dan2Card*>(card) ||
           dynamic_cast<const Ccs7710Card*>(card);
}

bool describeCpuSessionCard(SlotPeripheral* card, SessionArchive::Slot& r, std::string& error)
{
    r.identity = {1};
    if (dynamic_cast<SoftCardZ80*>(card)) r.kind = Card::SoftCardZ80;
    else if (dynamic_cast<SoftCardIICard*>(card)) r.kind = Card::SoftCardII;
    else if (dynamic_cast<AlsCpmCard*>(card)) r.kind = Card::AlsCpm;
    else if (auto* apc = dynamic_cast<ApplicardCard*>(card)) {
        r.kind = Card::Applicard;
        r.identity.insert(r.identity.end(), apc->rom().begin(), apc->rom().end());
    } else if (dynamic_cast<PremiumSoftCard*>(card)) {
        // Only the //e auxiliary slot holds one (captureAuxSlotSessionCard).
        if (card->busSlot() != PremiumSoftCard::kAuxSlot) {
            error = "sessions support the Premium SoftCard //e only in the //e auxiliary slot"; return false;
        }
        r.kind = Card::PremiumSoftCard;
    } else if (auto* ws = dynamic_cast<WorkstationCard*>(card)) {
        // A card without its dump never plugs (SlotCardFactory's ROM gate).
        if (!ws->romLoaded()) { error = unsupported(card); return false; }
        r.kind = Card::Workstation;
    } else if (auto* liron = dynamic_cast<LironCard*>(card)) {
        if (!liron->romLoaded()) { error = unsupported(card); return false; }
        r.kind = Card::Liron;
        r.identity = {1, uint8_t(liron->unitCount()), uint8_t(liron->busResponderEnabled())};
        r.identity.insert(r.identity.end(), liron->rom().begin(), liron->rom().end());
    } else if (auto* rev = dynamic_cast<scsi::AppleScsiCard*>(card)) {
        r.kind = Card::ScsiRevC;
        r.identity.assign(rev->firmware().begin(), rev->firmware().end());
    } else if (auto* dan = dynamic_cast<Dan2Card*>(card)) {
        r.kind = Card::Dan2;
        r.identity = {1, uint8_t(dan->epromLoaded())};
        if (dan->epromLoaded()) r.identity.insert(r.identity.end(), dan->rom().begin(), dan->rom().end());
    } else if (auto* ccs = dynamic_cast<Ccs7710Card*>(card)) {
        r.kind = Card::Ccs7710;
        r.identity = {1, uint8_t(ccs->promsLoaded())};
        if (ccs->promsLoaded()) r.identity.insert(r.identity.end(), ccs->rom().begin(), ccs->rom().end());
    } else { error = unsupported(card); return false; }
    return true;
}

std::unique_ptr<SlotPeripheral> makeCpuSessionCard(const SessionArchive::Slot& r, int slot,
                                                   SystemProfile profile, std::string& error)
{
    // Slot cards: a //c-class machine has no slot to seat one in
    // (SlotConfigurationCoordinator drops them), and the Premium SoftCard
    // lives in slot 0 only (makeAuxSlotSessionCard).
    if (profileConfig(profile).noPhysicalSlots || r.kind == Card::PremiumSoftCard) {
        error = "invalid session card identity in slot " + std::to_string(slot); return {};
    }
    return build(r, slot, error);
}

bool captureCpuSessionCard(SlotPeripheral* card, std::vector<uint8_t>& out,
                           std::size_t& mediaBytes, std::string& error)
{
    return appendState(*card, out, mediaBytes, error, /*withMedia=*/true);
}

std::unique_ptr<SlotPeripheral> prepareCpuSessionCard(const SessionArchive::Slot& r, int slot,
                                                      SlotPeripheral* live, std::size_t& mediaBytes,
                                                      std::string& error, double machineHz)
{
    auto card = build(r, slot, error);
    if (!card) return {};
    if (auto* ws = dynamic_cast<WorkstationCard*>(card.get())) {
        // Its dump is in the state, not the identity the restore compared.
        auto* liveWs = dynamic_cast<WorkstationCard*>(live);
        if (!liveWs || liveWs->rom() != ws->rom()) {
            error = "session card type/firmware differs in slot " + std::to_string(slot); return {};
        }
        // Clocks first: the blob's loader clamps the SCC remainder against
        // them, and the pacing check reads the card clock. Its remainders are
        // counted in the machine clock it was saved at — the one the load
        // puts the cards on (`machineHz`), which the live card may not be
        // running at yet (an in-place load onto a machine whose accelerator
        // is in another state).
        ws->setCpuClock(machineHz > 0.0 ? machineHz : static_cast<double>(liveWs->cpuClockHz()));
        ws->setStandardClock(static_cast<double>(liveWs->standardClockHz()));
    }
    if (!loadState(*card, r.state, live, mediaBytes, error)) return {};
    Blob canonical;
    std::size_t none = 0;
    std::string ignored;
    if (!appendState(*card, canonical, none, ignored, /*withMedia=*/false) || canonical != comparablePart(r)) {
        error = "invalid session card state in slot " + std::to_string(slot); return {};
    }
    return card;
}

void applyCpuSessionCard(SlotPeripheral* live, SlotPeripheral* prepared)
{
    if (auto* liron = dynamic_cast<LironCard*>(live)) {
        // Media first (swapped, so the prepared card leaves with the old
        // ones: replaceable by the preflight, never written), then the
        // runtime that points at them.
        // The prepared card's runtime is taken BEFORE the swap: its pending
        // WRITE names its bays' media by mount id, and those ids move here.
        auto* src = static_cast<LironCard*>(prepared);
        Blob runtime, sws[LironCard::kDrives];
        src->appendSessionRuntime(runtime);
        for (int d = 0; d < LironCard::kDrives; ++d) src->sessionDrive(d).appendSessionWriteState(sws[d]);
        const uint16_t unidisk = src->sessionUnidiskMask();
        for (int bay = 0; bay < LironCard::kMaxUnits; ++bay) {
            std::swap(liron->sessionImage(bay), src->sessionImage(bay));
            liron->sessionBlocks(bay).swapSessionMedia(src->sessionBlocks(bay));
        }
        (void)liron->loadSessionRuntime(runtime);
        for (int d = 0; d < LironCard::kDrives; ++d) {
            liron->sessionDrive(d).invalidateSessionCache();
            (void)liron->sessionDrive(d).loadSessionWriteState(sws[d].data(), sws[d].size());
        }
        liron->setSessionUnidiskMask(unidisk);
        return;
    }
    if (dynamic_cast<Dan2Card*>(live) || dynamic_cast<scsi::AppleScsiCard*>(live)) {
        Blob runtime;
        prepared->appendSnapshotState(runtime);
        const auto bays = live->blockBackings();
        const auto restored = prepared->blockBackings();
        for (size_t bay = 0; bay < bays.size(); ++bay) bays[bay]->swapSessionMedia(*restored[bay]);
        live->loadSnapshotState(runtime.data(), runtime.size());
        return;
    }
    Blob state;
    std::size_t none = 0;
    std::string ignored;
    if (appendState(*prepared, state, none, ignored, true))
        (void)loadState(*live, state, nullptr, none, ignored);   // prepared = validated
}

void wireCpuSessionCard(EmulationController& c, SlotPeripheral* card)
{
    // MainWindow_SlotConfig.cpp plugSoftCard / plugAlsCpm: the real bus and
    // the 6502 its $CnXX toggle halts.
    if (auto* sc = dynamic_cast<SoftCardZ80*>(card)) { sc->setMemory(&c.memory()); sc->setCpu(&c.cpu()); }
    if (auto* als = dynamic_cast<AlsCpmCard*>(card)) { als->setMemory(&c.memory()); als->setCpu(&c.cpu()); }
    // SlotConfigurationCoordinator_Build: the aux RAM, before the plug.
    if (auto* psc = dynamic_cast<PremiumSoftCard*>(card)) psc->setMemory(&c.memory());
    // plugLiron: the 3.5" mechanical-sound bank.
    if (auto* liron = dynamic_cast<LironCard*>(card)) liron->setFloppySound(&c.floppySound35());
    // The SoftCard II, the Applicard, the Workstation Card, the DAN ][ and
    // the CCS 7710 take nothing more than the factory gives them; the Z80
    // observer and the card trace are hung by SlotBus::plug, the clocks by
    // EmulationController::setVideoStandard (slot 0 included).
}

bool isAuxSlotSessionCard(const SlotPeripheral* card)
{
    return dynamic_cast<const PremiumSoftCard*>(card) != nullptr;
}

bool captureAuxSlotSessionCard(SlotPeripheral* card, bool iie, SessionArchive::Slot& r, std::string& error)
{
    auto* psc = dynamic_cast<PremiumSoftCard*>(card);
    if (!psc || !iie) { error = slotZeroRefusal(card); return false; }
    r.kind = Card::PremiumSoftCard;
    r.identity = {1};
    r.state.clear();
    std::size_t none = 0;
    return appendState(*psc, r.state, none, error, true);
}

bool prepareAuxSlotSessionCard(SlotPeripheral* live, bool iie, const SessionArchive::Slot& r,
                               std::unique_ptr<SlotPeripheral>& prepared, std::string& error)
{
    if (live && !(iie && isAuxSlotSessionCard(live))) { error = slotZeroRefusal(live); return false; }
    if (r.kind == Card::Empty) {
        if (!r.identity.empty() || !r.state.empty()) { error = "sessions require an empty slot 0"; return false; }
        if (live) { error = "session card type/firmware differs in the //e auxiliary slot"; return false; }
        return true;
    }
    if (r.kind != Card::PremiumSoftCard || !live) {
        error = "session card type/firmware differs in the //e auxiliary slot"; return false;
    }
    std::size_t none = 0;
    prepared = prepareCpuSessionCard(r, PremiumSoftCard::kAuxSlot, live, none, error);
    return prepared != nullptr;
}

std::unique_ptr<SlotPeripheral> makeAuxSlotSessionCard(const SessionArchive::Slot& r,
                                                       SystemProfile profile, std::string& error)
{
    if (r.kind == Card::Empty) return {};
    const auto& cfg = profileConfig(profile);
    // The factory seats it on a slotted //e only (SlotConfigurationCoordinator_Build).
    if (r.kind != Card::PremiumSoftCard || !cfg.iieMode || cfg.noPhysicalSlots) {
        error = "invalid session auxiliary-slot card"; return {};
    }
    return build(r, PremiumSoftCard::kAuxSlot, error);
}
}
