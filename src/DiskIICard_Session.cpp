// POM2 — GPL-3.0-or-later
#include "DiskIICard.h"
#include "CpuClock.h"
#include "DiskIIBootRom.h"
#include "DiskIIBootRom13.h"
#include "IWMDevice.h"
#include "SessionIO.h"

#include <memory>
#include <algorithm>
#include <cstdint>
#include <utility>

namespace {
// Bound deferred work from file input to one nominal revolution, matching
// the session LSS catch-up budget. Longer live bursts require a later capture.
constexpr uint64_t kMaxSessionWriteSpan = 400000;
bool sessionWriteSpanSafe(int count, int64_t start, uint64_t end)
{
    if (count <= 0) return true;
    if (start < 0) return false;
    const auto first = static_cast<uint64_t>(start);
    return end >= first ? end - first <= kMaxSessionWriteSpan : first - end <= 32;
}

// A write window still open with no transition in it (Q7 high, nothing laid
// yet): its start says how much surface the next splice covers. A live one
// opened 8.7 minutes ago is no machine anyone saves; a file that claims more
// is not trusted with the allocation (bug hunt 2026-12-04).
constexpr uint64_t kMaxOpenWindow = uint64_t{1} << 30;   // LSS cycles
bool openWindowSafe(bool writeMode, bool spinning, int64_t start, uint64_t now)
{
    if (!writeMode || !spinning) return true;   // not a window: the next Q7 rise sets it
    if (start < 0) return false;
    const auto first = static_cast<uint64_t>(start);
    return first <= now + 32 && (first > now || now - first <= kMaxOpenWindow);
}

void setSnapshotPath(std::vector<uint8_t>& runtime, size_t offset, const std::string& path)
{
    const auto* data = reinterpret_cast<const uint8_t*>(path.data());
    const auto identity = pom2::hashMediaBytes(data, path.size());
    for (int i = 0; i < 8; ++i) runtime[offset + size_t(i)] = uint8_t(identity >> (i * 8));
}
}

void DiskIICard::appendSdkTiming(std::vector<uint8_t>& out) const
{
    using namespace pom2::byteio;
    for (auto stamp : lastReadCycle_) putU64(out, stamp);
    for (auto phases : drivePhases_) putU8(out, phases);
    putU64(out, lastStep_.cycle);
    putU8(out, static_cast<uint8_t>(lastStep_.drive + 1));
    putU8(out, static_cast<uint8_t>(lastStep_.from));
    putU8(out, static_cast<uint8_t>(lastStep_.to));
    putU8(out, lastStep_.click ? 1 : 0);
}

bool DiskIICard::loadSdkTiming(const uint8_t* data, size_t size, bool apply)
{
    if (!data || size != 8 * 3 + 6) return false;
    pom2::byteio::Reader r(data, size);
    const std::array<uint64_t, 2> reads{r.u64(), r.u64()};
    const std::array<uint8_t, 2> phases{r.u8(), r.u8()};
    const auto cycle = r.u64();
    const auto drive = r.u8(), from = r.u8(), to = r.u8(), click = r.u8();
    for (const auto stamp : reads)
        if (stamp != kNeverRead && stamp >= (uint64_t{1} << 61)) return false;
    if (phases[0] > 15 || phases[1] > 15 || cycle >= (uint64_t{1} << 61) ||
        drive > kDriveCount || from >= DiskImage::kQuarterTracks ||
        to >= DiskImage::kQuarterTracks || click > 1) return false;
    if (apply) {
        lastReadCycle_ = reads;
        drivePhases_ = phases;
        lastStep_ = {cycle, static_cast<int>(drive) - 1, from, to, click != 0};
    }
    return true;
}

void DiskIICard::appendSessionIdentity(std::vector<uint8_t>& out) const
{
    out.push_back(1);
    out.push_back(iwmHost_ ? 1 : 0);
    auto prom = [&](bool loaded, const auto& bytes) {
        out.push_back(loaded ? 1 : 0);
        out.insert(out.end(), bytes.begin(), bytes.end());
    };
    prom(bootRomLoaded, bootRom);
    prom(bootRom13Loaded, bootRom13);
    prom(p6RomLoaded, p6Rom);
    prom(p6Rom13Loaded, p6Rom13);
}

namespace {
// FNV-1a 64 of POM2's own boot pages (DiskIIBootRom.h, DiskIIBootRom13.h) as
// v1.1.0 to v1.3.2 built them, slots 1 to 7, the 16-sector page then the
// 13-sector one (v1.2.3 to v1.3.2). A state those releases saved carries
// that page in its identity, and v1.3.3 rewrote both: without this list every
// libretro-v1.3.2 state of a //c, a //c+ or a machine with no disk2.rom was
// refused (bug hunt 2026-12-16, pass 3). When a page changes, the outgoing
// one's hashes go here; pom2_core_api pins the current slot-6 pages.
constexpr uint64_t kEarlierPom2BootPages[] = {
    0x0f23bdc4605867c7ull, 0x945f99b2d23c1808ull, 0x1a17d7bf0c735dd5ull, 0x06f537c85524270eull,
    0x56c735e9f524f6cbull, 0xe2db2677030bd63cull, 0xd900ef77f0efe539ull,
    0x0e3251bb742406c9ull, 0x3f742ccd678e84c7ull, 0x0792b3e3e37d6981ull, 0x065d6beebad9ab13ull,
    0x4c767754b5e15581ull, 0x01fbabd5a0f3c75full, 0xb78ad842ff62ef59ull,
};

uint64_t pageHash(const uint8_t* bytes, std::size_t size)
{
    uint64_t h = 1469598103934665603ull;
    for (std::size_t i = 0; i < size; ++i) h = (h ^ bytes[i]) * 1099511628211ull;
    return h;
}
}  // namespace

bool DiskIICard::sessionIdentityAccepts(const std::vector<uint8_t>& saved) const
{
    std::vector<uint8_t> live;
    appendSessionIdentity(live);
    if (saved.size() != live.size() || saved[0] != live[0] || saved[1] != live[1]) return false;
    // POM2's own page, of this build (for this slot) or of an earlier
    // release. Asked of BOTH pages: once a state of an earlier release has
    // been loaded, the card runs that page, and a state of this release
    // must still load (two save slots, one from each). Until the fourth
    // pass of 2026-12-16 only the card's page was asked, and only against
    // this build's: going back was refused.
    const auto ownPage = [this](const uint8_t* bytes, std::size_t size, bool thirteen) {
        const auto& now = thirteen ? pom2::buildDiskIIBootRom13(slot_).rom
                                   : pom2::buildDiskIIBootRom(slot_).rom;
        if (now.size() == size && std::equal(now.begin(), now.end(), bytes)) return true;
        // THIS slot's earlier page only: POM2's page is built for its slot
        // (`$C0nC`, `LDX #$n0`), and an SDK state does not record where its
        // Disk II sat, so a slot-5 page installed at $C600 would poll slot
        // 5's switches (bug hunt pass 9, 2026-12-17; the list's order was
        // checked against v1.3.2's builders).
        if (slot_ < 1 || slot_ > 7) return false;
        return pageHash(bytes, size) == kEarlierPom2BootPages[(thirteen ? 7 : 0) + (slot_ - 1)];
    };
    std::size_t pos = 2;
    // A PROM: its loaded flag and its bytes. `boot`: 0 the 16-sector page,
    // 1 the 13-sector one, -1 a sequencer (always byte for byte).
    const auto prom = [&](std::size_t size, int boot) {
        const std::size_t at = pos;
        pos += 1 + size;
        if (saved[at] != live[at]) return false;
        const auto first = saved.begin() + std::ptrdiff_t(at + 1);
        if (std::equal(first, first + std::ptrdiff_t(size), live.begin() + std::ptrdiff_t(at + 1))) return true;
        if (boot < 0 || !saved[at]) return false;
        return ownPage(saved.data() + at + 1, size, boot == 1) &&
               ownPage(live.data() + at + 1, size, boot == 1);
    };
    return prom(bootRom.size(), 0) && prom(bootRom13.size(), 1) &&
           prom(p6Rom.size(), -1) && prom(p6Rom13.size(), -1);
}

bool DiskIICard::installSessionIdentity(const std::vector<uint8_t>& bytes)
{
    if (bytes.size() != 2 + 4 + bootRom.size() + bootRom13.size() + p6Rom.size() + p6Rom13.size() ||
        bytes[0] != 1 || bytes[1] > 1) return false;
    size_t pos = 2;
    auto prom = [&](bool& loaded, auto& rom) {
        if (bytes[pos] > 1) return false;
        loaded = bytes[pos++] != 0;
        std::copy_n(bytes.data() + pos, rom.size(), rom.begin()); pos += rom.size();
        return true;
    };
    iwmHost_ = bytes[1] != 0;
    const bool ok = prom(bootRomLoaded, bootRom) && prom(bootRom13Loaded, bootRom13) &&
                    prom(p6RomLoaded, p6Rom) && prom(p6Rom13Loaded, p6Rom13);
    lssTable_ = std::any_of(p6Rom.begin(), p6Rom.end(), [](uint8_t b) { return b != 0; });
    return ok;
}

bool DiskIICard::appendSessionState(std::vector<uint8_t>& out, std::string& error,
                                    bool compactSurfaces) const
{
    if (!sessionWriteSpanSafe(writePosition, writeStartTime, lssCycle) ||
        !openWindowSafe(writeMode, active != MODE_IDLE, writeStartTime, lssCycle)) {
        error = "Disk II pending write burst exceeds session budget"; return false;
    }
    std::vector<uint8_t> b, runtime;
    appendSnapshotState(runtime);
    // D2S1 v4's fixed controller header is followed by two optional nibble
    // captures. Bind their path hashes to the private session medium name.
    std::vector<uint8_t> session(runtime.begin(), runtime.begin() + std::ptrdiff_t(kSnapFixedBytes));
    size_t pos = kSnapFixedBytes;   // never a literal: see the header
    for (int d = 0; d < kDriveCount; ++d) {
        if (!runtime[pos++]) { session.push_back(0); continue; }
        setSnapshotPath(runtime, pos, "(session disk)");
        // The per-track "owed to the file" flags are this host's
        // bookkeeping (when it last saved, whether it restored since):
        // out of a state two machines compare. A restore works them out
        // again against its own file (bindSnapshotBacking), and a
        // session's media are detached (bug hunt 2026-11-25: a netplay
        // mismatch once a game had written to its disk).
        const std::size_t flags = pos + 8 + DiskImage::kMediaSnapshotBytes - DiskImage::kTracks;
        std::fill(runtime.begin() + static_cast<std::ptrdiff_t>(flags),
                  runtime.begin() + static_cast<std::ptrdiff_t>(flags + DiskImage::kTracks), std::uint8_t{0});
        // The surface is the rewind's copy of the tracks — what a rewind
        // rolls a nibble write back with. A session's media record (below)
        // carries the very same tracks, so the session keeps it once: flag
        // 2 and the identity, no surface (2026-11-30: 234 KB a mounted
        // writable floppy, beyond DEFLATE's window from its twin).
        const std::size_t end = pos + 8 + (compactSurfaces ? 0 : DiskImage::kMediaSnapshotBytes);
        session.push_back(compactSurfaces ? 2 : 1);
        session.insert(session.end(), runtime.begin() + std::ptrdiff_t(pos), runtime.begin() + std::ptrdiff_t(end));
        pos += 8 + DiskImage::kMediaSnapshotBytes;
    }
    session.insert(session.end(), runtime.begin() + std::ptrdiff_t(pos), runtime.end());
    pom2::sessionio::blob(b, session);
    for (int d = 0; d < kDriveCount; ++d) {
        std::vector<uint8_t> media;
        if (!images[d].appendSessionMedia(media, error)) return false;
        if (!ejecting_[d].expired() || !images[d].sessionCaptureReady()) {
            error = "Disk II eject/write-back is still pending"; return false;
        }
        pom2::sessionio::blob(b, media);
    }
    out.insert(out.end(), b.begin(), b.end());
    return true;
}

namespace {
// A compact runtime (flag 2: "the surface is the media record's") back to the
// form the rewind loader and every check after it read: flag 1, the identity,
// the drive's tracks as its media record restored them, owed flags clear.
// Flags 0 and 1 pass through — files written before 2026-11-30 carry both
// copies, and today's rule for them stands: the runtime's copy is applied
// last and wins, a track it changes is owed to the file. False on a flag 2
// whose drive holds no writable nibble surface (an empty drive, a WOZ, a
// protected disk: capture never writes one there) or a malformed layout.
bool expandSessionSurfaces(std::vector<uint8_t>& runtime, const DiskImage* const images[2],
                           std::size_t fixedBytes, std::string& error)
{
    if (runtime.size() < fixedBytes || runtime[0] != 'D' || runtime[1] != '2' ||
        runtime[2] != 'S' || runtime[3] != '1' || runtime[4] < 3) return true;   // the loader judges it
    std::vector<uint8_t> full(runtime.begin(), runtime.begin() + std::ptrdiff_t(fixedBytes));
    std::size_t q = fixedBytes;
    bool compact = false;
    for (int d = 0; d < 2; ++d) {
        if (q >= runtime.size()) return true;
        const uint8_t cap = runtime[q++];
        full.push_back(cap == 2 ? 1 : cap);
        if (cap == 0) continue;
        const std::size_t body = cap == 1 ? 8 + DiskImage::kMediaSnapshotBytes : 8;
        if (cap > 2 || runtime.size() - q < body) return true;
        full.insert(full.end(), runtime.begin() + std::ptrdiff_t(q), runtime.begin() + std::ptrdiff_t(q + body));
        q += body;
        if (cap == 1) continue;
        const DiskImage& image = *images[d];
        if (!image.isLoaded() || image.isWoz() || image.isFileWriteProtected()) {
            error = "invalid session Disk II surface reference"; return false;
        }
        image.appendMediaSnapshot(full);
        std::fill(full.end() - DiskImage::kTracks, full.end(), std::uint8_t{0});
        compact = true;
    }
    if (!compact) return true;
    full.insert(full.end(), runtime.begin() + std::ptrdiff_t(q), runtime.end());
    runtime = std::move(full);
    return true;
}
}

bool DiskIICard::prepareSessionState(const uint8_t* data, size_t len,
                                    SessionRestore& out, std::string& error, bool allowWoz, bool allowWritable,
                                    const std::vector<uint8_t>* preWrite, int preWriteVersion) const
{
    // No refusal on a write in progress here: this card may be one a rebuild
    // already restored from this very session, and a session saved mid-sector
    // carries Q7 high — refused on its second pass, the load left the running
    // machine half replaced. The live machine's write ends with the load, as
    // at any change of disk; only a disk with unsaved changes holds it back,
    // and that is said before anything is touched (SessionMachine.cpp,
    // diskWriteFinished) — short of the save made for this load, which holds
    // everything the disk keeps (writeSavedForLoad).
    for (int d = 0; d < kDriveCount; ++d)
        if (owesWriteBack(d) ||
            !ejecting_[d].expired()) {
            error = "Disk II has unsaved changes or a pending eject"; return false;
        }
    pom2::sessionio::Reader r(data, len);
    SessionRestore staged;
    if (!r.blob(staged.runtime, 1024 * 1024)) {
        error = "invalid session Disk II runtime"; return false;
    }
    // File validation must never flush a captured burst, including on a
    // rejection before the untrusted timeline has been checked.
    const auto discardValidator = [](DiskIICard* card) {
        card->setWriteBackEnabled(false);
        delete card;
    };
    auto validator = std::unique_ptr<DiskIICard, decltype(discardValidator)>(
        new DiskIICard(slot_), discardValidator);
    validator->bootRom = bootRom; validator->bootRomLoaded = bootRomLoaded;
    validator->bootRom13 = bootRom13; validator->bootRom13Loaded = bootRom13Loaded;
    validator->p6Rom = p6Rom; validator->p6RomLoaded = p6RomLoaded;
    validator->lssTable_ = lssTable_;
    validator->p6Rom13 = p6Rom13; validator->p6Rom13Loaded = p6Rom13Loaded;
    validator->iwmHost_ = iwmHost_;
    for (int d = 0; d < kDriveCount; ++d) {
        std::vector<uint8_t> media;
        if (!r.blob(media, allowWoz ? 16u * 1024u * 1024u + 4096 : 256u * 1024u)) {
            error = "invalid session Disk II media length"; return false;
        }
        if (!validator->images[d].loadSessionMedia(media.data(), media.size(), error, allowWritable)) return false;
        if (!allowWoz && validator->images[d].isWoz()) {
            error = "WOZ media requires session version 2"; return false;
        }
    }
    if (!r.done()) { error = "trailing session Disk II data"; return false; }
    const DiskImage* const restored[2] = { &validator->images[0], &validator->images[1] };
    if (!expandSessionSurfaces(staged.runtime, restored, kSnapFixedBytes, error)) return false;
    for (int d = 0; d < kDriveCount; ++d) staged.writeBack[static_cast<std::size_t>(d)] = restored[d]->isWriteBackEnabled();
    validator->loadSnapshotState(staged.runtime.data(), staged.runtime.size());
    // Rewind blobs originate in-process; sessions are file input. A canonical
    // layout alone does not prove its clocks are safe: an active LSS with a
    // gigantic catch-up gap would hold the CPU lock for billions of ticks.
    constexpr uint64_t maxClock = uint64_t(INT64_MAX) / 4;
    const uint64_t target = validator->cpuCycleTotal <= maxClock
        ? validator->cpuCycleTotal * 2 : 0;
    bool valid = validator->cpuCycleTotal <= maxClock &&
        validator->lssCycle <= target + 32 &&
        validator->motorOffDelay >= 0 && validator->motorOffDelay <= 2 * POM2_CPU_CLOCK_HZ;
    for (int d = 0; d < kDriveCount; ++d) {
        const auto anchor = validator->revolutionStartLssCycle[d];
        valid = valid && (anchor == kNeverRev ||
            (anchor >= 0 && uint64_t(anchor) <= target + 32));
    }
    // The catch-up a loaded drive owes is run cycle by cycle against its
    // flux: bounded here. An EMPTY selected drive's is bounded by
    // stepEmptyDrive itself, which skips whole periods of the sequencer's
    // pulse-less loop (DiskIICard_Sequencer.cpp), so a stale clock — what
    // an older POM2 saved for a drive it synced only when read — loads and
    // costs a few hundred cycles; refusing it would refuse those sessions.
    if (validator->useBitLss && validator->active != MODE_IDLE &&
        validator->images[validator->activeDrive].isLoaded()) {
        valid = valid && (validator->lssCycle >= target || target - validator->lssCycle <= 400000);
    }
    // A stopped angle is inside one revolution (rememberStoppedPosition): a
    // negative or huge one overflowed the anchor arithmetic at motor-on.
    for (int d = 0; d < kDriveCount; ++d)
        valid = valid && validator->stoppedPosition[d] >= 0 &&
                validator->stoppedPosition[d] <= INT32_MAX;
    valid = valid && openWindowSafe(validator->writeMode, validator->active != MODE_IDLE,
                                    validator->writeStartTime, validator->lssCycle);
    if (validator->writePosition > 0) {
        valid = valid && sessionWriteSpanSafe(validator->writePosition,
            validator->writeStartTime, validator->lssCycle);
        for (int i = 0; i < validator->writePosition; ++i)
            valid = valid && validator->writeBuffer[i] >= validator->writeStartTime &&
                uint64_t(validator->writeBuffer[i]) <= validator->lssCycle + 32;
    }
    if (!valid) { error = "invalid session Disk II timeline"; return false; }
    std::vector<uint8_t> canonical;
    validator->appendSnapshotState(canonical);
    if (canonical != staged.runtime) {
        error = "invalid or unsupported session Disk II state"; return false;
    }
    // The PREWRITE entry goes onto the validator, which holds the drives and
    // the runtime this state restores, and must come back out unchanged.
    if (preWrite && !preWrite->empty()) {
        if (!validator->loadPreWriteRecord(preWrite->data(), preWrite->size(), preWriteVersion, error))
            return false;
        canonical.clear();
        validator->appendPreWriteRecord(canonical, preWriteVersion);
        if (canonical != *preWrite) { error = "invalid session Disk II pre-write record"; return false; }
        staged.preWrite = *preWrite;
        staged.preWriteVersion = preWriteVersion;
    }
    for (int d = 0; d < kDriveCount; ++d) {
        staged.media[d] = std::make_unique<DiskImage>(std::move(validator->images[d]));
        // Retire the source mount metadata after transferring its buffers.
        validator->images[d].eject();
    }
    out = std::move(staged);
    return true;
}

bool DiskIICard::bindSdkBacking(SessionRestore& prepared, const std::string& backing, int drive,
                                const DiskImage* live)
{
    if (drive < 0 || drive >= kDriveCount) return false;
    if (!prepared.media[drive]->bindSnapshotBacking(backing, live))
        return false;
    // The prepared capture was validated in its detached form. Update the
    // identity of the writable nibble surface to match its new backing. The
    // captures follow the fixed header in drive order, each one optional.
    size_t pos = kSnapFixedBytes;
    for (int d = 0; d < drive; ++d)
        if (prepared.runtime[pos++]) pos += 8 + DiskImage::kMediaSnapshotBytes;
    if (prepared.runtime[pos])
        setSnapshotPath(prepared.runtime, pos + 1, backing);
    return true;
}

void DiskIICard::applySessionState(SessionRestore&& prepared)
{
    // Caller preflighted every card and the CPU/MEX, under the same lock.
    // Outgoing media are clean; incoming media cannot write to host files.
    struct RestoreScope {
        pom2::IWMDevice* iwm;
        ~RestoreScope() { if (iwm) iwm->setRestoring(false); }
    } scope{iwm_};
    if (iwm_) iwm_->setRestoring(true);
    for (int d = 0; d < kDriveCount; ++d) images[d] = std::move(*prepared.media[d]);
    syncFluxClock();
    loadSnapshotState(prepared.runtime.data(), prepared.runtime.size());
    for (int d = 0; d < kDriveCount; ++d)
        if (images[d].isLoaded() && !images[d].isFileWriteProtected())
            images[d].setWriteBackEnabled(prepared.writeBack[static_cast<std::size_t>(d)]);
    // A copy of a track taken on this timeline is not the session's (or the
    // SDK state's): only a rewind keeps it (DiskIICard_Cycles.cpp). The
    // state's own record replaces it, checked against these very drives by
    // prepareSessionState; a state without one leaves none.
    forgetPreWrite();
    std::string ignored;
    if (!prepared.preWrite.empty())
        (void)loadPreWriteRecord(prepared.preWrite.data(), prepared.preWrite.size(),
                                 prepared.preWriteVersion, ignored);
    // A write open on a sector image goes on being recorded from here: a
    // step with Q7 high keeps the track it reaches (an empty record: the head
    // stood past the image's last track when the state was saved).
    const DiskImage& open = images[activeDrive];
    if (writeSessionOpen(activeDrive) && open.isLoaded() && !open.isWoz() && !open.isNib())
        preWriteOpen_[static_cast<std::size_t>(activeDrive)] = true;
}

// ── The PREWRITE entry (docs/session-format.md) ─────────────────────────────
// The drive the controller is writing to, then for each track the write has
// reached (in the order it reached them): track u8, the card time of the copy
// u64, and the stretch of the copy that differs from the track as the state
// holds it — start u16, length u16 (0-6656, 0 with start 0 when equal), the
// copy's nibbles from start on, across the index — and, from version 2, the
// last slot the legacy gate laid there, u16 (0xFFFF unknown: the LSS reads it
// off its burst's framing, which the state carries). The restored track with
// that stretch laid over it is the copy, byte for byte. Never `exchanged` at
// a capture: an exchange and its undo happen under one lock. Only tracks the
// image has are ever recorded (takePreWriteRecord).
void DiskIICard::appendPreWriteRecord(std::vector<uint8_t>& out, int version) const
{
    using namespace pom2::byteio;
    const int d = activeDrive;
    const auto& kept = preWrite_[static_cast<std::size_t>(d)];
    if (kept.empty() || !writeSessionOpen(d)) return;
    putU8(out, static_cast<uint8_t>(d));
    putU8(out, static_cast<uint8_t>(kept.size()));
    for (const auto& k : kept) {
        const int n = images[d].trackNibbles(k.track);
        int start = 0, length = 0;
        differingArc(images[d], k.track, k.nibbles, start, length);
        putU8(out, static_cast<uint8_t>(k.track));
        putU64(out, k.since);
        putU16(out, static_cast<uint16_t>(start));
        putU16(out, static_cast<uint16_t>(length));
        for (int i = 0; i < length; ++i)
            out.push_back(k.nibbles[static_cast<std::size_t>((start + i) % n)]);
        if (version >= 2) putU16(out, k.end < 0 ? uint16_t{0xFFFF} : static_cast<uint16_t>(k.end));
    }
}

bool DiskIICard::loadPreWriteRecord(const uint8_t* data, std::size_t len, int version, std::string& error)
{
    forgetPreWrite();
    const auto refuse = [&] { error = "invalid session Disk II pre-write record"; return false; };
    pom2::byteio::Reader r(data, len);
    if (!data || !r.has(2)) return refuse();
    const int d = r.u8();
    const int count = r.u8();
    // Written only for the drive being written to, a sector image.
    if (d >= kDriveCount || count < 1 || count > DiskImage::kTracks || !writeSessionOpen(d)) return refuse();
    const DiskImage& img = images[d];
    if (!img.isLoaded() || img.isWoz() || img.isNib()) return refuse();
    std::vector<PreWriteTrack> kept;
    kept.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        if (!r.has(1 + 8 + 2 + 2)) return refuse();
        PreWriteTrack k;
        k.track = r.u8();
        k.since = r.u64();
        const int n = img.trackNibbles(k.track);
        const int start = r.u16(), length = r.u16();
        if (k.track >= DiskImage::kTracks || k.since > cpuCycleTotal ||
            (!kept.empty() && k.since < kept.back().since) || start >= n || length > n ||
            !r.has(static_cast<std::size_t>(length))) return refuse();
        for (const auto& other : kept) if (other.track == k.track) return refuse();
        for (int j = 0; j < DiskImage::kNibblesPerTrack; ++j)
            k.nibbles[static_cast<std::size_t>(j)] = img.nibbleAt(k.track, j);
        for (int j = 0; j < length; ++j) k.nibbles[static_cast<std::size_t>((start + j) % n)] = r.u8();
        if (version >= 2) {
            if (!r.has(2)) return refuse();
            const int end = r.u16();
            if (end != 0xFFFF && end >= n) return refuse();
            k.end = end == 0xFFFF ? -1 : end;
            k.endAt = cpuCycleTotal;   // where the state stands: the count as it was there
        }
        kept.push_back(std::move(k));
    }
    if (r.pos != r.n) return refuse();
    preWrite_[static_cast<std::size_t>(d)] = std::move(kept);
    preWriteOpen_[static_cast<std::size_t>(d)] = true;
    preWriteReach_ = cpuCycleTotal;
    return true;
}
