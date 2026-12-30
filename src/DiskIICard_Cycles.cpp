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

#include "DiskIICard.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include "ByteIO.h"
#include "FloppySoundSink.h"
#include "Logger.h"

// The card is the last owner of both drives' writes: `SlotBus` destroys it at
// quit, at a headless run's end, when an SDK Core or the libretro core goes,
// and on a rebuild (which flushed first and refuses when that failed). Here
// rather than in DiskIICard.cpp, which is at its size ceiling.
DiskIICard::~DiskIICard()
{
    (void)flushPendingWrites();
    DiskIICard::rescueUnsavedMedia();
}

void DiskIICard::rescueUnsavedMedia()
{
    // What that last save could not put in a file goes to a rescue copy, and
    // the user is told where (MediaRescue.h). No-op when it saved.
    for (int d = 0; d < kDriveCount; ++d) (void)images[d].rescueUnsaved("Disk II");
}

// The rewind frame's record. Here and not in DiskIICard_Session.cpp: every
// program that links the card links this file, and the vtable needs them.
std::array<uint8_t, 2> DiskIICard::drivePhasesFromLatch() const
{
    std::array<uint8_t, 2> lines{};
    if (useBitLss ? active != MODE_IDLE : motorOn.load())
        for (int i = 0; i < 4; ++i)
            if (phaseOn[i]) lines[std::size_t(activeDrive)] |= static_cast<uint8_t>(1 << i);
    return lines;
}

// 1.3.3 kept a stale copy for an enabled drive on a Disk II host; its frames
// and sessions load with the lines that drive really sees.
void DiskIICard::refreshEnabledDrivePhases()
{
    if (useBitLss ? active != MODE_IDLE : motorOn.load())
        drivePhases_[std::size_t(activeDrive)] = drivePhasesFromLatch()[std::size_t(activeDrive)];
}

void DiskIICard::appendStepPacing(std::vector<uint8_t>& out) const
{
    if (lastStep_.drive < 0 && drivePhases_ == drivePhasesFromLatch()) return;   // nothing to carry
    const auto step = static_cast<uint64_t>(lastStep_.drive + 1) |
        static_cast<uint64_t>(lastStep_.from) << 8 | static_cast<uint64_t>(lastStep_.to) << 16 |
        static_cast<uint64_t>(lastStep_.click ? 1 : 0) << 24 |
        static_cast<uint64_t>(drivePhases_[0]) << 32 | static_cast<uint64_t>(drivePhases_[1]) << 40;
    pom2::putReplayPacing(out, "D2P", { lastStep_.cycle, step });
}

namespace {
constexpr std::size_t kStepPacingBytes = 4 + 2 * 8;   // "D2P" and its two words
constexpr char kWritePacingTag[4] = "D2W";
}

// "D2P": the pending head step; then, while a sector image is being written,
// "D2W" and the PREWRITE entry of a session (below). Either may be missing.
void DiskIICard::appendReplayPacing(std::vector<uint8_t>& out) const
{
    appendStepPacing(out);
    // A disk whose file is read-only takes no write, so it has nothing to
    // give back; the frame does not carry its tracks either.
    if (!writeSessionOpen(activeDrive) || images[activeDrive].isFileWriteProtected()) return;
    const std::size_t at = out.size();
    out.insert(out.end(), kWritePacingTag, kWritePacingTag + sizeof kWritePacingTag);
    appendPreWriteRecord(out);
    if (out.size() == at + sizeof kWritePacingTag) out.resize(at);   // no write recorded
}

void DiskIICard::loadReplayPacing(const uint8_t* data, std::size_t len)
{
    if (!data) return;
    uint64_t w[2] = {};
    if (pom2::getReplayPacing(data, std::min(len, kStepPacingBytes), "D2P", w, 2)) {
        const auto field = [&w](int shift) { return static_cast<int>((w[1] >> shift) & 0xFF); };
        const int drive = field(0), from = field(8), to = field(16), click = field(24);
        if (w[0] >= (uint64_t{1} << 61) || (w[1] >> 48) != 0 || drive > kDriveCount ||
            from >= DiskImage::kQuarterTracks || to >= DiskImage::kQuarterTracks || click > 1 ||
            field(32) > 15 || field(40) > 15) return;
        lastStep_ = PendingStep{ w[0], drive - 1, from, to, click != 0 };
        drivePhases_ = { static_cast<uint8_t>(field(32)), static_cast<uint8_t>(field(40)) };
        refreshEnabledDrivePhases();
        data += kStepPacingBytes;
        len -= kStepPacingBytes;
    }
    // The copy is stored as its difference from the frame's own tracks, so it
    // means nothing on a drive that did not take them (another disk is in it).
    if (len <= sizeof kWritePacingTag || !frameTracksApplied_[static_cast<std::size_t>(activeDrive)] ||
        !std::equal(kWritePacingTag, kWritePacingTag + sizeof kWritePacingTag, data)) return;
    std::string ignored;
    (void)loadPreWriteRecord(data + sizeof kWritePacingTag, len - sizeof kWritePacingTag, 2, ignored);
}

// Where the platter of `drive` stands, kept for when its spindle turns again
// — a spindle resumes where it stopped, it does not snap back to index.
// [D] MAME floppy.cpp:871-876 @ b2a182f0b7: mon_w(true) saves
// m_stopped_position on EVERY on→off, and wozfdc.cpp:269-290 calls it on the
// old drive of a $C0nA/$C0nB swap. The swap used to skip it, so a two-drive
// copy re-entered each drive at a stale angle (index, if it had never
// coasted to a stop) — bug hunt 2026-11-07. A drive whose anchor is already
// cleared keeps what it had.
void DiskIICard::rememberStoppedPosition(int drive)
{
    if (revolutionStartLssCycle[drive] == kNeverRev) return;
    const int period = images[drive].trackPeriod(headQuarterTrack[drive]);
    stoppedPosition[drive] = period > 0
        ? static_cast<int64_t>((lssCycle - static_cast<uint64_t>(
              revolutionStartLssCycle[drive])) % static_cast<uint64_t>(period))
        : 0;
}

bool DiskIICard::readRecently(uint64_t maxBusCycles) const
{
    const auto lastRead = lastReadCycle_[activeDrive];
    return motorOn && !writeMode && lastRead != kNeverRead
        && cpuCycleTotal >= lastRead && cpuCycleTotal - lastRead <= maxBusCycles;
}

// The write session, as the background autosave must see it (DiskIICard.h,
// autosavedMedia): no capture of a drive the controller is writing to.
bool DiskIICard::writeSessionOpen(int drive) const
{
    return validDrive(drive) && drive == activeDrive && writeMode && spinning();
}

// ── A disk changed in the middle of a sector write ───────────────────────
// [C] DOS 3.3 RWTS WRITE16 ($B82A): Q7 goes high for one sector, some 350
//     nibbles at 32 us, about 11 ms, and drops at its end; ProDOS's write
//     has the same shape.
// [B] Sather, Understanding the Apple II, ch. 9: the drive buffers nothing,
//     the controller shifts each bit straight to the head, so a diskette
//     pulled in the middle of that write keeps the part of the sector laid
//     down so far, and the rest of the old one after it.
// A person needs seconds to change a floppy: on the machine, the write that
// was running has long ended, on the disk that was in the drive, when the
// next one goes in. A mount here lands between two bus cycles, and a session
// restored mid-sector holds the machine still in the middle of a data field,
// so POM2 makes that true itself, at every change of medium (insert, eject,
// the swap of a session's copy, the card's teardown):
//   - the write ends with the change, as if Q7 had dropped: the incoming
//     disk never takes the rest of the sector. Doing otherwise tore the
//     sector on both disks. [F] What a disk slid in with the write current
//     on would take is not measured; a hand is not that fast.
//   - the outgoing disk keeps what the head laid down. A WOZ or a .nib
//     stores the part-written sector, as the diskette would. A sector image
//     (.dsk/.do/.po) cannot hold a sector that does not decode: its save
//     would be refused until the guest rewrote that sector, which DOS never
//     does on its own. So, unless every sector of the track still decodes,
//     it gets the sector being written back as it was when the write began
//     (from `preWrite_`, the track as the write found it): that one
//     sector's new contents are lost, as on the diskette, and every other
//     write the guest made is kept.
//     A head stepped while Q7 is high carries the write onto the next track
//     and leaves the first one torn: each track the write reaches is kept as
//     the head first found it (`notePreWriteStep`), and each torn one gets
//     its unfinished sector back.
//     A Step Back or a rewind that lands inside the write keeps the record
//     (`keepPreWriteAcrossRestore`), and a rewind frame taken during a write
//     carries it (appendReplayPacing). A session or an SDK state (the libretro
//     core's save states, its run-ahead and rewind included) saved during a
//     write carries the record of the drive being written in its PREWRITE
//     section (appendPreWriteRecord): for each track
//     the write reached, only the stretch of the copy that differs from the
//     track as saved — the arc the write has laid down, a few hundred bytes
//     for a sector — so a disk restored mid-write, then saved or ejected,
//     keeps that sector as it was before the write. A copy taken on this
//     timeline is not the restored one's: applySessionState replaces it by
//     the state's, or by none for a state without the section (an older
//     POM2's), whose sector image then refuses the part-written sector as
//     before. The core's autosave still waits for the write to end
//     (Core::diskBeingWritten).
//   - the same holds when the head is taken away from a write that stays
//     in the drive: the drive deselected with Q7 still high (selectDrive;
//     the write goes on over the drive selected, which takes a record as at
//     a Q7 rise, `notePreWriteSelect`), or the spindle stopping under an
//     open write — when it really stops, the 556's coast run out, or at a
//     RESET, which stops it at once ([B] Sather, Understanding the Apple
//     II, p. 9-13: RESET "turns off the drive almost immediately";
//     `cutPreWrite`). The write ends there;
//     a sector image gets the sector it was in the middle of back as the
//     write found it, at that moment, and keeps every sector it completed.
//     Each drive keeps its own record, so a Step Back into the write on the
//     first drive still finds its copy.
//   - where the line is: what removes the head from the write (a change of
//     disk, a session load, a deselect, the spindle stopping) cuts it, and
//     the host cannot store what is left; what the program's own write
//     logic does is the program's — Q7 dropped in the middle of a sector, a
//     sector written whole but wrong — and a sector image still refuses
//     such a track and saves the surface beside it as `.recovered.woz`
//     (rule 2 of DiskImage_WriteBack.cpp). So does a track the cut write
//     never reached, or whose copy does not decode either.
//   - sector by sector, not track by track: [C] DOS 3.3 RWTS — each sector
//     is an address field (D5 AA 96, D5 AA B5 on 13 sectors; eight 4-and-4
//     nibbles; DE AA EB) that WRITE16 ($B82A) never rewrites, then the gap
//     and data field it lays down once it has read it. The unfinished sector
//     is the one whose data field holds the last slot the write laid (the
//     legacy gate's own count, the LSS burst's framing; the last nibble it
//     changed when neither is known), unless the write ran through that
//     field's DE AA; from the end of its address field to that slot the
//     copy's bytes come back (`restoreUnfinishedSector`). Read off the WRITE,
//     never off what decodes: a torn 6-and-2 field passes its checksum when
//     the value at the cut is the old one, about one time in 64. A write that
//     laid address fields too (a format, a nibble copier: any address field
//     of the track differs from the copy, or moved) need not line up with the
//     old layout, and an old data field under a new label would decode as
//     another sector: that track goes back whole, as the write found it
//     (completed sectors on it with it, as before 2026-12-02), when that
//     decodes; else it stays and is refused.
//   - tracks the image does not have (35 and on: a 40-track DOS, a copier
//     stepping beyond 34) are never recorded: no write reaches them, and a
//     state must never carry what this build would refuse to load.
// A save of a disk that stays in the drive while the write goes on takes the
// same pre-write tracks and gives the live ones back (flushOutgoingForSwap).
// So does the save a session load makes before it replaces the machine
// (captureWriteForLoad, SessionMachine.cpp): the load then ends the write,
// and goes through only while nothing has been written since that save.
// The program in the middle of its write goes on storing to the latch, now
// in read mode, and drops Q7 itself; it could only notice through the data
// register its loop reads for timing ([C] RWTS's `ORA $C08C,X`), whose value
// it throws away.
namespace {
void copyTrack(const DiskImage& img, int track, DiskImage::TrackBuffer& out)
{
    for (int i = 0; i < DiskImage::kNibblesPerTrack; ++i)
        out[static_cast<std::size_t>(i)] = img.nibbleAt(track, i);
}
// The track a restore brings back differs from its copy only where the
// write laid nibbles down since the copy: one arc of the turn, no longer
// than the time elapsed allows. [B] Sather, Understanding the Apple II,
// ch. 9: a bit cell is 4 us, so a byte takes 32 cycles to shift out ([C]
// RWTS's self-sync bytes take 40): the head lays at most one nibble per 32
// cycles. [F] The slack of 64 for the bytes a splice re-frames at its ends
// is a margin, not a measurement. Differences anywhere else mean the copy is
// of another timeline.
bool onlyTheWrittenArcDiffers(const DiskImage& img, int track,
                              const DiskImage::TrackBuffer& copy, uint64_t elapsed)
{
    const uint64_t arc = elapsed / 32 + 64;
    if (arc >= static_cast<uint64_t>(DiskImage::kNibblesPerTrack)) return true;
    int start = 0, length = 0;
    DiskIICard::differingArc(img, track, copy, start, length);
    return static_cast<uint64_t>(length) <= arc;
}

constexpr int kAddressField = 3 + 8 + 3;   // prologue, 4-and-4 volume/track/sector/sum, epilogue

// Do the copy and the live track hold the same address fields, in the same
// places? They do unless the write laid address fields itself (a format, a
// nibble copier), whose new layout need not line up with the old one.
bool sameAddressFields(const DiskImage& img, int track, const DiskImage::TrackBuffer& copy)
{
    const int n = img.trackNibbles(track);
    const uint8_t kind = img.is13Sector() ? 0xB5 : 0x96;
    for (int p = 0; p < n; ++p) {
        const auto live = [&](int k) { return img.nibbleAt(track, (p + k) % n); };
        const auto old = [&](int k) { return copy[static_cast<std::size_t>((p + k) % n)]; };
        const bool inLive = live(0) == 0xD5 && live(1) == 0xAA && live(2) == kind;
        const bool inCopy = old(0) == 0xD5 && old(1) == 0xAA && old(2) == kind;
        if (inLive != inCopy) return false;
        for (int k = 3; inLive && k < kAddressField; ++k)
            if (live(k) != old(k)) return false;
    }
    return true;
}

// The sector a write was in the middle of, back from `copy` (the track as the
// write found it); the sectors it completed stay. `end` is the last slot the
// write laid on the track (-1 unknown: the last nibble it changed stands in).
// Which sector is unfinished is read off the WRITE, not off what decodes: a
// torn 6-and-2 field passes its checksum about one time in 64. The model and
// its grades are at the top of this file. True when the image changed.
bool restoreUnfinishedSector(DiskImage& img, int track, const DiskImage::TrackBuffer& copy, int end)
{
    const int n = img.trackNibbles(track);
    const auto at = [n](int i) { return ((i % n) + n) % n; };
    const auto prologue = [&](int p, uint8_t third) {
        return img.nibbleAt(track, p) == 0xD5 && img.nibbleAt(track, at(p + 1)) == 0xAA &&
               img.nibbleAt(track, at(p + 2)) == third;
    };
    int start = 0, length = 0;
    DiskIICard::differingArc(img, track, copy, start, length);
    if (length == 0) return false;                     // nothing the write laid shows
    DiskImage::TrackBuffer live{};
    copyTrack(img, track, live);
    const auto put = [&](const DiskImage::TrackBuffer& from, int first, int count) {
        for (int i = 0; i < count; ++i)
            img.writeNibbleAt(track, at(first + i), from[static_cast<std::size_t>(at(first + i))]);
    };
    if (!sameAddressFields(img, track, copy)) {
        // A format: an old data field under a new address field could decode
        // as another sector. The whole track as the write found it, when that
        // decodes (what this code did before 2026-12-02); else it stays, and
        // its save is refused.
        put(copy, 0, n);
        if (img.trackHoldsEverySector(track)) return true;
        put(live, 0, n);
        return false;
    }
    const uint8_t address = img.is13Sector() ? 0xB5 : 0x96;
    const int field = 3 + (img.is13Sector() ? 410 : 342) + 1 + 2;   // through the epilogue's DE AA
    if (end < 0) end = at(start + length - 1);
    // The nearest prologue at or before the write's end. A data field: the
    // write is inside it. An address field: it ended in that field (laid with
    // the bytes it already had) or the gap after it, and no sector is torn.
    int dataAt = -1;
    for (int back = 0; back < field && dataAt < 0; ++back) {
        const int p = at(end - back);
        if (prologue(p, 0xAD)) dataAt = p;
        else if (prologue(p, address)) break;
    }
    if (dataAt < 0 || at(end - dataAt) + 1 >= field) return false;   // a gap, or a field complete
    // The unfinished field, from the end of its address field: the gap and
    // the prologue the write laid before it may sit a nibble or two off the
    // old ones. [C] DOS 3.3 RWTS's gap 2 is 5-10 sync nibbles; 64 is a margin.
    int first = dataAt;
    for (int back = kAddressField; back < 64; ++back)
        if (prologue(at(dataAt - back), address)) { first = at(dataAt - back + kAddressField); break; }
    const int count = at(end - first) + 1;
    bool changed = false;
    for (int i = 0; i < count && !changed; ++i)
        changed = img.nibbleAt(track, at(first + i)) != copy[static_cast<std::size_t>(at(first + i))];
    put(copy, first, count);
    return changed;
}
}  // namespace

// The shortest arc of the turn that holds every nibble where `copy` and the
// track differ: the complement of the widest run between two differences,
// across the index too. Ties go to the first run found, so the same pair
// always gives the same arc (the PREWRITE record's canonical form).
void DiskIICard::differingArc(const DiskImage& img, int track, const DiskImage::TrackBuffer& copy,
                              int& start, int& length)
{
    const int n = img.trackNibbles(track);
    int first = -1, last = -1, widestGap = 0;
    start = 0;
    length = 0;
    for (int i = 0; i < n; ++i) {
        if (img.nibbleAt(track, i) == copy[static_cast<std::size_t>(i)]) continue;
        if (first < 0) first = i;
        else if (i - last > widestGap) { widestGap = i - last; start = i; }
        last = i;
    }
    if (first < 0) return;
    if (first + n - last > widestGap) { widestGap = first + n - last; start = first; }
    length = n - widestGap + 1;
}

void DiskIICard::takePreWriteRecord(int drive)
{
    forgetPreWrite(drive);
    savedForLoadValid_ = false;
    const DiskImage& img = images[drive];
    if (!img.isLoaded() || img.isWoz() || img.isNib()) return;
    preWriteOpen_[static_cast<std::size_t>(drive)] = true;
    preWriteReach_ = cpuCycleTotal;
    const int track = DiskImage::wholeTrackOf(headQuarterTrack[drive]);
    if (track >= DiskImage::kTracks) return;   // past the image's last track: nothing to keep
    auto& kept = preWrite_[static_cast<std::size_t>(drive)];
    kept.reserve(2);
    kept.emplace_back();
    kept.back().track = track;
    kept.back().since = cpuCycleTotal;
    copyTrack(img, track, kept.back().nibbles);
}

int DiskIICard::writeEndOn(int drive, const PreWriteTrack& kept) const
{
    if (kept.end >= 0) return kept.end;
    return images[drive].lastFramedSlot(kept.track, static_cast<int64_t>(kept.since) * 2);
}

void DiskIICard::noteLegacyWriteEnd()
{
    const int track = DiskImage::wholeTrackOf(headQuarterTrack[activeDrive]);
    for (auto& kept : preWrite_[static_cast<std::size_t>(activeDrive)])
        if (kept.track == track) {
            kept.end = trackPos[activeDrive];
            kept.endAt = cpuCycleTotal;
        }
}

void DiskIICard::notePreWriteTrack()
{
    headTrail_[activeDrive].stamp(headQuarterTrack[activeDrive], spinning(), !writingInhibited());   // Q7 rise
    takePreWriteRecord(activeDrive);
}

void DiskIICard::notePreWriteSelect(int previous)
{
    headTrail_[previous].stamp(headQuarterTrack[previous], spinning(), writeMode && !images[previous].isWriteProtected());
    // Q7 low: a drive chosen between two writes, which the next rise records.
    if (!writeMode || previous == activeDrive) return;
    if (spinning()) cutPreWrite(previous);   // the head leaves that write
    takePreWriteRecord(activeDrive);
}

void DiskIICard::cutPreWrite(int drive)
{
    DiskImage& img = images[drive];
    if (!img.isLoaded() || img.isWoz() || img.isNib() || img.isFileWriteProtected()) return;
    ++loadSaveEvents_;   // the disk changes under any save made for a load
    int restored = 0;
    for (auto& kept : preWrite_[static_cast<std::size_t>(drive)])
        if (!kept.exchanged &&
            restoreUnfinishedSector(img, kept.track, kept.nibbles, writeEndOn(drive, kept))) ++restored;
    if (restored)
        pom2::log().info("Disk II", "drive " + std::to_string(drive + 1) +
            ": a write cut in the middle of a sector (drive deselected or spindle "
            "stopped); that sector keeps what it held before the write");
}

void DiskIICard::notePreWriteStep()
{
    // Q7 low: a seek between two writes, which the next rise records.
    auto& kept = preWrite_[static_cast<std::size_t>(activeDrive)];
    if (!writeMode || !preWriteOpen_[static_cast<std::size_t>(activeDrive)]) return;
    const int track = DiskImage::wholeTrackOf(headQuarterTrack[activeDrive]);
    if (track >= DiskImage::kTracks) return;   // the image has no such track
    for (const auto& k : kept) if (k.track == track) return;
    kept.emplace_back();
    kept.back().track = track;
    kept.back().since = cpuCycleTotal;
    copyTrack(images[activeDrive], track, kept.back().nibbles);
}

bool DiskIICard::usePreWriteTracks(int drive)
{
    if (!validDrive(drive) || preWrite_[static_cast<std::size_t>(drive)].empty() ||
        !writeSessionOpen(drive)) return false;
    DiskImage& img = images[drive];
    if (!img.isLoaded() || img.isWoz() || img.isNib() || img.isFileWriteProtected())
        return false;
    bool any = false;
    for (auto& kept : preWrite_[static_cast<std::size_t>(drive)]) {
        // Q7 is still high for a few nibbles after the epilogue: a write
        // through it has finished its sector, and that track is kept.
        if (kept.exchanged) continue;
        DiskImage::TrackBuffer live{};
        copyTrack(img, kept.track, live);
        if (!restoreUnfinishedSector(img, kept.track, kept.nibbles, writeEndOn(drive, kept)))
            continue;   // nothing unfinished there: left as it is
        kept.live.assign(live.begin(), live.end());
        kept.exchanged = any = true;
    }
    return any;
}

void DiskIICard::keepLiveTracks(int drive)
{
    if (!validDrive(drive)) return;
    DiskImage& img = images[drive];
    for (auto& kept : preWrite_[static_cast<std::size_t>(drive)]) {
        if (!kept.exchanged) continue;
        for (int i = 0; i < DiskImage::kNibblesPerTrack && !kept.live.empty(); ++i)
            img.writeNibbleAt(kept.track, i, kept.live[static_cast<std::size_t>(i)]);
        kept.live.clear();
        kept.exchanged = false;
    }
}

// A rewind restore (the ring, Step Back, Run Back, the scrub; a session or an
// SDK state goes through applySessionState instead) lands at card time t.
// Each drive's record was taken at the last write start on that drive of
// this timeline, at C, and nothing replaced it up to `reach`, the furthest
// time the card has stood at since: no write start on it lies in (C, reach],
// so at any t of [C, reach] the last write on that drive began at C, and its
// tracks were as the record holds them — whether the write is still going on
// at t or has ended since, as on the live timeline. Outside that span —
// before C, or ahead of anything the record has seen (an abandoned replay put
// back on the present after the replay had replaced it) — it is forgotten.
// Each kept track must also differ from the restored one only along the arc
// the write could have covered since its copy: anything else is another
// timeline's (a run-up the replay never verified).
// A frame taken during a write brings that write's record itself, right after
// this (loadReplayPacing), and it replaces the one kept here: until 2026-12-24
// a frame inside a write that was not the last one on its drive came back with
// no record, and that write, cut by a deselect or a motor stop, left its
// sector torn and its track refused at the save.
void DiskIICard::keepPreWriteAcrossRestore(uint64_t cardTimeBefore)
{
    ++loadSaveEvents_;   // the tracks are the restored ones: no save holds
    preWriteReach_ = std::max(preWriteReach_, cardTimeBefore);
    const uint64_t t = cpuCycleTotal;
    for (int d = 0; d < kDriveCount; ++d) {
        auto& kept = preWrite_[static_cast<std::size_t>(d)];
        if (kept.empty()) { preWriteOpen_[static_cast<std::size_t>(d)] = false; continue; }
        bool keep = t >= kept.front().since && t <= preWriteReach_;
        // A track the head first reached after t: not yet written at t.
        if (keep) kept.erase(std::remove_if(kept.begin(), kept.end(),
            [t](const PreWriteTrack& k) { return k.since > t; }), kept.end());
        for (auto& k : kept) {
            k.exchanged = false;
            k.live.clear();
            // The legacy gate's count from the future: at t the gate stood at
            // trackPos on the track it writes, if it was writing. Otherwise
            // (the coast, a track the head left with Q7 high) the count holds
            // when it was last set at or before t on the timeline just run —
            // a restore back in time: no write moved it in (endAt, t]. Lost
            // there, the last nibble the write CHANGED stood in, and a
            // completed sector whose last bytes equal the old ones (a save
            // that changes a few bytes) read as unfinished and went back to
            // its old contents at the next save or eject (bug hunt 2026-12-03).
            const bool writing = !useBitLss && d == activeDrive && writeMode && motorOn && motorOffDelay <= 0;
            if (writing && k.track == DiskImage::wholeTrackOf(headQuarterTrack[d])) {
                k.end = trackPos[d];
                k.endAt = t;
            } else if (!(k.end >= 0 && k.endAt <= t && t <= cardTimeBefore)) {
                k.end = -1;
            }
            keep = keep && onlyTheWrittenArcDiffers(images[d], k.track, k.nibbles, t - k.since);
        }
        if (!keep) forgetPreWrite(d);
    }
    resumePreWriteRecording();
}

// A write open on a sector image goes on being recorded after a restore: a step
// with Q7 high keeps the track it reaches (with no record yet, the head stood
// past the image's last track at the capture).
void DiskIICard::resumePreWriteRecording()
{
    const DiskImage& img = images[activeDrive];
    if (writeSessionOpen(activeDrive) && img.isLoaded() && !img.isWoz() && !img.isNib())
        preWriteOpen_[static_cast<std::size_t>(activeDrive)] = true;
}

// ── The PREWRITE entry (docs/session-format.md) ─────────────────────────────
// Of a session or an SDK state; a rewind frame carries the same bytes in its
// PACEn (appendReplayPacing), which is why it is in this file.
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
    const auto refuse = [&] { error = "invalid session Disk II pre-write record"; return false; };
    pom2::byteio::Reader r(data, len);
    if (!data || !r.has(2)) return refuse();
    const int d = r.u8();
    const int count = r.u8();
    if (d >= kDriveCount) return refuse();
    // This drive's record only: the other's is of this timeline too, or was
    // forgotten by the caller.
    forgetPreWrite(d);
    // Written only for the drive being written to, a sector image.
    if (count < 1 || count > DiskImage::kTracks || !writeSessionOpen(d)) return refuse();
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

void DiskIICard::endWritesForReplacement()
{
    // A disk saved for this load holds in its file what it keeps
    // (captureWriteForLoad): nothing more reaches the file, so the teardown
    // neither saves the unfinished sector nor refuses it under the lock.
    for (int d = 0; d < kDriveCount; ++d)
        if (writeSavedForLoad(d)) images[d].detachFromHost();
    for (int d = 0; d < kDriveCount; ++d) endWriteForMediaChange(d);
}

bool DiskIICard::captureWriteForLoad(int drive, DiskImage::PendingWriteBack& out,
                                     LoadSaveStamp& stamp, std::string& error)
{
    out = DiskImage::PendingWriteBack{};
    if (!writeSessionOpen(drive)) return true;
    DiskImage& img = images[drive];
    // An autosave still in flight: nothing is captured behind it, and the
    // load's own check names the disk.
    if (!img.hasPendingWriteBack() || !img.sessionCaptureReady()) return true;
    commitInFlightWrite();                          // the burst so far, as flushDrive folds it
    const bool preWrite = usePreWriteTracks(drive);
    const bool ok = img.takeWriteBack(out);
    if (preWrite) keepLiveTracks(drive);            // the write goes on until the load
    if (!ok) {
        error = img.getLastError();
        out = DiskImage::PendingWriteBack{};
        return false;
    }
    stamp = {writeFlushCount, loadSaveEvents_};
    return true;
}

void DiskIICard::noteWriteSavedForLoad(int drive, const LoadSaveStamp& stamp)
{
    if (stamp.flushes != writeFlushCount || stamp.events != loadSaveEvents_ ||
        !writeSessionOpen(drive)) return;
    savedForLoad_ = stamp;
    savedForLoadValid_ = true;
}

bool DiskIICard::writeSavedForLoad(int drive) const
{
    return savedForLoadValid_ && savedForLoad_.flushes == writeFlushCount &&
           savedForLoad_.events == loadSaveEvents_ && writeSessionOpen(drive) &&
           images[drive].sessionCaptureReady();
}

void DiskIICard::endWriteForMediaChange(int drive)
{
    headTrail_[drive].clear();   // the trail belongs to the outgoing disk
    forgetPreWrite(drive);
    if (!writeSessionOpen(drive)) return;
    if (active) address = static_cast<uint8_t>(address & ~0x08);   // as $C0nE
    writeMode     = false;
    writePosition = 0;
    pom2::log().info("Disk II", "drive " + std::to_string(drive + 1) +
        ": the disk (or the whole machine) changed in the middle of a sector "
        "write; that write ends here, on the outgoing disk");
}

namespace {
/// A forced capture that was not taken, reported as a commit that failed: the
/// caller (EmulationController::syncFloppyMedia) waits on it and names the
/// reason, and nothing about the medium changes.
class DeferredCapture final : public pom2::MediaCommitOperation {
public:
    explicit DeferredCapture(std::string why) { r_.error = std::move(why); }
    bool ready() const override { return true; }
    pom2::MediaCommitResult wait() override { return r_; }
private:
    pom2::MediaCommitResult r_;
};
}  // namespace

std::shared_ptr<pom2::MediaCommitOperation>
DiskIICard::DriveAutosave::pollAutosave(pom2::MediaCommitExecutor& executor, bool force)
{
    DiskImage& img = card_.images[drive_];
    if (!card_.writeSessionOpen(drive_)) return img.pollAutosave(executor, force);
    // The controller is mid-write on this drive: collect, never capture. The
    // timed autosave takes the disk once the write ends and the drive has
    // been quiet, as it always did.
    auto inFlight = img.pollAutosaveHeld(executor);
    // A medium that owes no capture lets its own poll answer: it captures
    // nothing. Asked of the image's own `pending`, not of the protection
    // flags: the notch (isWriteProtected) set mid-write stops further folds
    // but leaves the dirty, part-written tracks — and the image's poll still
    // captures those, so the bypass took the torn sector after all.
    if (!force || !img.autosaveCaptureOwed())
        return force ? img.pollAutosave(executor, force) : inFlight;
    return std::make_shared<DeferredCapture>(
        "drive " + std::to_string(drive_ + 1) + " is being written to; its disk "
        "is saved once the write ends (sync again then; a RESET ends a write "
        "the program never finishes)");
}

pom2::MediumPersistence DiskIICard::DriveAutosave::persistence() const
{
    return card_.images[drive_].persistence();
}

// ── The write head's window, spliced outside a Q7 fall ───────────────────
// Splice the burst the controller is part-way through into the ACTIVE
// drive's image: the paths that abandon a write outside the Q7 falling edge
// (insert, eject, flush, a session load's capture, RESET, a head step) used
// to just zero the cursor, losing the sector.
//
// A window with NO transition is spliced too on a WOZ, since it erases:
// [B] Sather, Understanding the Apple II (1983), p. 9-8 (archive.org OCR
//     text): "the high/low state of the WRITE signal determines the
//     direction of the magnetic field set up in the read/write head", and
//     the erase head carries a direct current while writing — a window
//     with no reversal leaves no flux behind.
// [D] MAME wozfdc.cpp:306-314 @ f34f0250 splices on Q7 falling whatever
//     write_position holds. POM2 needed a transition until 2026-12-04, so a
//     pure erase left the old surface (bug hunt 2026-12-04).
// A nibble image has no cell to erase (its framing skips zero cells), so it
// takes an empty window only at a step (`evenEmpty`), where the window must
// not run on: a window opened on one track and spliced after a step erased
// the new track (WOZ) or framed the first nibble at the OLD start's angle.
void DiskIICard::commitInFlightWrite(bool evenEmpty)
{
    if (active == MODE_IDLE || !writeCurrentOn() || !writeBackEnabled) return;
    DiskImage& img = images[activeDrive];
    if (writePosition <= 0 && !img.isWoz() && !evenEmpty) return;
    // MAME's write gate — see `writingInhibited()`.
    if (writingInhibited()) {
        writePosition = 0; writeLineActive = false;
        writeStartTime = static_cast<int64_t>(lssCycle);   // re-based, as below
        return;
    }
    if (!img.isLoaded()) return;
    // Same call, same anchors as the drive-swap splice in selectDrive():
    // the burst is timed against the drive's own revolution start.
    img.writeFlux(headQuarterTrack[activeDrive], writeStartTime,
                  static_cast<int64_t>(lssCycle), writePosition, writeBuffer,
                  revolutionStartLssCycle[activeDrive]);
    if (writePosition > 0 || img.isWoz()) ++writeFlushCount;
    writePosition = 0;
    // `writeLineActive` is NOT reset: it is the level the head is writing,
    // and the burst goes on after this commit. Dropping it inverted one bit
    // of the sector in flight (bug hunt 2026-09-16); MAME resets it only in
    // lss_start. The window IS re-based, as every flush site does: a burst
    // that continued was otherwise re-spliced from the old start, taken for
    // a new burst by writeFlux and shifted one nibble early (same hunt).
    writeStartTime = static_cast<int64_t>(lssCycle);
}

// ── The IWM's asynchronous mode, on a //c+'s 5.25" disks ────────────────
// [B] IWM Device Specification rev 19 (Apple, 1982-09-24), mode register, bit
// 1 set, and p. 3 for the 2 us; [D] MAME iwm.cpp @ mame0289 (`is_sync`, `m_async_update`), as POM2's
// own port IWMDevice has it: a whole byte stays in the data register until
// the CPU has read it, 2 us more, then the register is 0 until the next one.
// The Disk II's sequencer lets go of it some eight cycles after it is whole.
// [C] The //c+ ROM sets mode $02 for its 5.25" drives and takes 38 cycles
// between the 86th and the 87th byte of a data field ($DC3C-$DC57), too long
// for a Disk II when the one before was read late. Through the P6 that field
// failed on every turn for as long as the CPU met the disk at the same point;
// it had passed by luck until the track took its true length (2026-12-13).
//
// The byte gate's three fields hold it, unused on this one and in every state
// already: the byte, whether it is still to be read, and (cycleAccum) whether
// the sequencer still shows it.
bool DiskIICard::iwmHoldsNibble() const
{
    return iwmHost_ && (iwmMode & 0x02) != 0 && !writeMode && !loadMode &&
           active != MODE_IDLE && images[activeDrive].isLoaded();
}

void DiskIICard::iwmLatchNibble()
{
    const bool whole = (lssData & 0x80) != 0;
    if (whole && cycleAccum == 0) { dataLatch = lssData; byteReady = true; }
    cycleAccum = whole ? 1 : 0;
}

uint8_t DiskIICard::iwmTakeNibble()
{
    iwmLatchNibble();
    const uint8_t v = byteReady ? dataLatch : uint8_t{0};
    byteReady = false;
    return v;
}

// What $C0nC reads on the byte-level gate while no nibble is ready: the next
// one arriving, one bit per four CPU cycles, so bit 7 stays clear until it is
// whole. [B] Sather, Understanding the Apple II, ch. 9: the data register is
// a shift register, and the CPU sees it shift. The gate gave the last nibble
// with bit 7 cleared, the same byte for the whole wait: Wizardry V looks for
// a second drive by reading nine times 22 cycles apart and wanting nine
// changes ([C] $BEBE-$BECD; AppleWin GH#748), which no self-sync gap gave it.
uint8_t DiskIICard::legacyShiftRegister() const
{
    const DiskImage& img = images[activeDrive];
    const int track = DiskImage::wholeTrackOf(headQuarterTrack[activeDrive]);
    const int bits  = cycleAccum / 4;                  // 0..7: cycleAccum is below 32
    const uint8_t next = img.nibbleAt(track, (trackPos[activeDrive] + 1) % img.trackNibbles(track));
    return static_cast<uint8_t>(next >> (8 - bits));
}

// Q7 falling. [D] MAME wozfdc.cpp:306-315 @ mame0289: `floppy->write_flux(write_start_time,
// now, write_position, write_buffer);` — splice the in-flight events into the track, on the same
// revolution anchor as the read path (write_flux → find_position, floppy.cpp
// :1209-1243, :1067-1089).
//
// Then the head is where the burst ended. A WOZ played at 32 needs nothing for
// that: its cells do not move (another cell width: burstEndAngle). A nibble image does: its angles come from the width of
// every nibble (DiskImage::computeCellWidths, 10 cells for a $FF of a run),
// so a burst that changes the widths BEFORE the head moves the head. DOS 3.2's
// INIT fills its 13 data fields with $FF written at 8 cells each, the track
// grew by a quarter, and the head fell back three sectors: the first address
// it read was never sector 0's, the only one it takes (`$BF92: LDA $2D / BEQ`),
// and INIT ended in I/O ERROR after 65 tries (2026-12-13; the DOS of
// AppleWin GH#537). So the anchor is put back under the last nibble written.
void DiskIICard::endWriteBurst()
{
    DiskImage& img = images[activeDrive];   // a WOZ: an erase too
    if (active && img.isLoaded() && writeBackEnabled
        && (writePosition > 0 || img.isWoz()) && !writingInhibited()) {
        const int     qt  = headQuarterTrack[activeDrive];
        const int64_t now = static_cast<int64_t>(lssCycle);
        int64_t&      rev = revolutionStartLssCycle[activeDrive];
        img.writeFlux(qt, writeStartTime, now, writePosition, writeBuffer, rev);
        ++writeFlushCount;
        const int64_t angle = img.burstEndAngle(qt, now);
        if (rev >= 0 && angle >= 0 && now >= angle) rev = now - angle;
    }
    writePosition = 0;
}

void DiskIICard::advanceCycles(int cycles)
{
    // A caller's batch can straddle the spindle-stop deadline. Catch up
    // only to that deadline while the motor is still running, then advance
    // the remaining CPU time with the motor stopped. Otherwise the LSS
    // processes extra flux/PROM states, making later reads depend on the
    // caller's batch size (even after lssStart resets the read register).
    // The deadline in CPU cycles: motorOffDelay is stock time (setCpuClock).
    // The ratio is bus ticks per CPU cycle: below 1 under an accelerator,
    // ABOVE 1 under a FASTChip set below 1 MHz (0.2 MHz: 5). Only ratio 1
    // means "the same count"; it used to be `ratio >= 1`, which put a slow
    // CPU's deadline up to 5x late, and the batch ran the disk past the stop
    // (bug hunt 2026-10-31).
    const double ratio = motorClock_.ratio();
    if (motorOffDelay > 0) {
        const int toDeadline = ratio == 1.0 ? motorOffDelay
            : static_cast<int>(std::ceil(motorOffDelay / ratio));
        if (cycles > toDeadline) {
            const int remaining = cycles - toDeadline;
            advanceCycles(toDeadline);
            advanceCycles(remaining);
            return;
        }
    }

    // The LSS, the spindle and the stepper run on the card's 2 MHz Q3 and
    // the disk's own rotation — wall-clock, not the 6502's. An accelerator
    // only shortens the CPU cycle, so the timeline below is in STOCK bus
    // cycles (MAME's wozfdc runs on machine time). The ratio follows each
    // chunk's speed, slow windows included (applyAcceleratorClock).
    const uint64_t stock = motorClock_.busTicks(static_cast<uint64_t>(cycles));
    cpuCycleTotal += stock;

    // Idle drive on the bit-level path (motor off AND spin-down elapsed):
    // nothing below would do anything — lssSync() returns on MODE_IDLE, the
    // spin-down countdown is over — so skip straight out. A plugged Disk II
    // is the common case and its drive is idle most of the time, yet this is
    // called once per emulated instruction through the slot fan-out.
    if (useBitLss && active == MODE_IDLE && motorOffDelay <= 0) return;

    // The legacy gate only runs with media present (the sequencer runs on an
    // empty drive too, below). The spin-down delay must tick REGARDLESS of
    // media: a motor-off on
    // an empty selected drive still has to time out and stop, otherwise
    // motorOn / active stay stuck on forever (drive LED never clears, the
    // spin-down sound never fires). The early `return` here used to skip the
    // countdown below whenever the active drive had no disk.
    if (!useBitLss) {
        // [B] Apple 050-0005-01, C3 pin 11 (W PROT) and pin 12
        // (gated Q3). A sense shifts twice per stock cycle, even with
        // no disk inserted. Keep the controller byte in the existing
        // sequencer register so an eject or gate change cannot lose it.
        if (!iwmHost_ && motorOn && loadMode && !writeMode && stock) {
            const unsigned n = stock >= 4 ? 8u : static_cast<unsigned>(stock * 2);
            const unsigned fill = senseWriteProtect() ? 0xFFu : 0u;
            lssData = static_cast<uint8_t>((lssData >> n) | (fill << (8 - n)));
        }
        if (motorOn && images[activeDrive].isLoaded()) {
            legacyAdvance(static_cast<int>(stock));
            // The gate writes only with the motor on, not through the
            // coast: where the write reached is the slot it stands on
            // (cutPreWrite). Inside the motor test, so an idle drive pays
            // no second read of the atomic per instruction.
            if (writeMode && writeBackEnabled && motorOffDelay <= 0) noteLegacyWriteEnd();
        }
    } else {
        // MAME wozfdc: catch up the LSS to the new CPU time. lss_sync
        // skips when active == MODE_IDLE so a stopped drive is cheap. An
        // EMPTY drive is caught up too (stepEmptyDrive): it was only on a
        // read until 2026-12-04, and its clock then stood as far behind as
        // the guest had been quiet — a select of the other drive ran that
        // whole gap through the flux walker under the state lock.
        lssSync();
        if (iwmHoldsNibble()) iwmLatchNibble();
    }

    // Tick the spin-down delay. When it expires the motor truly stops
    // (active drops to MODE_IDLE).
    if (motorOffDelay > 0) {
        motorOffDelay -= static_cast<int>(stock);
        if (motorOffDelay <= 0) stopSpindle();
    }
}

void DiskIICard::stopSpindle()
{
    headTrail_[activeDrive].stamp(headQuarterTrack[activeDrive], spinning(), writeMode && !writingInhibited());
    // Freeze the byte gate's visible register at timeout. During sense
    // lssData already contains the shifted WPT samples.
    if (!useBitLss && !iwmHost_ && !loadMode && !writeMode)
        lssData = !images[activeDrive].isLoaded() ? 0xFF
                : byteReady ? dataLatch : legacyShiftRegister();
    motorOffDelay = 0;
    motorOn       = false;
    lastReadCycle_.fill(kNeverRead);
    if (cardTrace()) {                   // the spindle really stops (DiskIICard.h)
        flushSeekRun();
        traceLine("DISK S" + std::to_string(busSlot()) + ",D" +
                  std::to_string(activeDrive + 1) + " motor stopped");
    }
    if (active == MODE_DELAY) {
        active = MODE_IDLE;
        // Commit any in-flight write splice BEFORE invalidating
        // the revolution anchor: the transitions in writeBuffer
        // were captured under THIS spin's timeline, so they must
        // be reduced with THIS spin's anchor (MAME mon_w(true)
        // keeps writes and m_revolution_start_time coherent).
        // Deferring to the eventual Q7L flush would pair the
        // old-timeline buffer with kNeverRev — the exact
        // mixed-anchor corruption the writeFlux anchor exists
        // to eliminate.
        DiskImage& img = images[activeDrive];
        // A WOZ takes an empty window too: an erase (commitInFlightWrite).
        if (writeCurrentOn() && writeBackEnabled && img.isLoaded()
            && (writePosition > 0 || img.isWoz()) && !writingInhibited()) {
            img.writeFlux(headQuarterTrack[activeDrive],
                          writeStartTime,
                          static_cast<int64_t>(lssCycle),
                          writePosition, writeBuffer,
                          revolutionStartLssCycle[activeDrive]);
            ++writeFlushCount;
        }
        // Whether or not it was spliced: a burst the gate refused
        // (notch, phase 1, write-back off) is timed against the spin
        // that just ended, and a later Q7L would splice it against
        // the cleared anchor — onto a disk un-notched meanwhile.
        writePosition  = 0;
        writeStartTime = static_cast<int64_t>(lssCycle);
        // MAME `floppy_image_device::mon_w(true)`: when the
        // controller actually stops driving the spindle, the
        // drive's revolution timestamp becomes `attotime::never`.
        // POM2's equivalent: clear the anchor — after remembering
        // WHERE the platter stopped ([D] MAME `bc9aec5a`, 2026-10-03):
        // a spindle resumes where it stopped, it does not snap back
        // to index. `docs/audits/parite-floppy-2026-11-01.md`.
        rememberStoppedPosition(activeDrive);
        revolutionStartLssCycle[activeDrive] = kNeverRev;
        // The 556 has timed out: MOTOR ON low clears the sequencer's six
        // flip-flops and stops its clock (DiskIICard_Sequencer.cpp). After
        // the splice above, which needed the write line as it stood.
        clearSequencerFlipFlops();
    }
    // The platter stops under a write still on: the head leaves it here,
    // the burst above folded in first (the model is at the top of the file).
    if (writeMode) cutPreWrite(activeDrive);
    if (sound_) sound_->motor(false, images[activeDrive].isLoaded());
}

// ── The angle survives a head step ──────────────────────────────────────
// A disk turns as one piece: when the head moves to another track, the same
// RADIUS of the platter is under it, so the head is the same FRACTION of a
// revolution past the index on the new track as it was on the old one.
//
// [B] WOZ 2.1 reference, "Cross-Track Synchronization"
//     (applesaucefdc.com/woz/reference2/, fetched 2026-11-05) — "you need to
//     start the new bitstream at the same relative bitstream position …
//     account for the fact that track lengths are inconsistent on a disk due
//     to fluctuations in drive speed … new_position = current_position *
//     new_track_length / current_track_length. Remember to maintain the bit
//     position even when on an empty track (TMAP value of 0xFF) … using a
//     fake length of 51,200 bits (6400 bytes) works very well."
// [D] MAME imagedev/floppy.cpp find_position @ mame0289 — gets the same
//     result for free: every track is stretched to one fixed `m_rev_time`,
//     so an offset in TIME is already a fraction of a turn.
//
// POM2 is not MAME here. It gives each bit cell a fixed duration, so a
// track's period is its cell count times that duration and the tracks of one
// WOZ do NOT share a revolution time. The angle was kept as
// `(now - anchor) mod period`, an offset in cycles, and the anchor was left
// alone by a step — so the offset carried over, not the fraction. From 90 %
// of a 50,000-cell track the head arrived at 86.5 % of its 52,000-cell
// neighbour: 3.5 % of a turn, some 220 nibbles, in the wrong place. Software
// that times one track against another read a different sector than on the
// machine. Until 2026-11-05 the comment at `getNextTransition` claimed
// parity with `find_position`; the arithmetic matched, the premise did not.
//
// The anchor (or, with the spindle stopped, the remembered position) is
// re-based so the fraction holds. Rounded to nearest, not truncated: a seek
// is up to 160 steps and a floor would walk the platter backwards by half a
// cycle each. No state is added, so snapshots are unchanged. Two tracks of
// one length are left alone, which is every .dsk/.do/.po as loaded; once the
// guest writes to such an image its tracks drift apart by a few cells (the
// period is the PADDED cell count, and a write lays its own sync runs down),
// and the carry then applies there too, by ratios within 0.1 % of 1.
void DiskIICard::carryAngleAcrossStep(int drive, int fromQt, int toQt)
{
    if (!validDrive(drive)) return;
    headTrail_[drive].step(fromQt, toQt, drive == activeDrive && spinning(), writeMode && !writingInhibited());
    const DiskImage& img = images[drive];
    if (!img.isLoaded()) return;
    const auto periodOf = [&img](int qt) -> int64_t {
        const int p = img.trackPeriod(qt);
        return p > 0 ? p : kEmptyTrackPeriodLss;
    };
    const int64_t from = periodOf(fromQt), to = periodOf(toQt);
    if (from == to) return;
    const auto rescale = [from, to](int64_t pos) {
        pos %= from;
        if (pos < 0) pos += from;
        return ((pos * to + from / 2) / from) % to;
    };
    int64_t& anchor = revolutionStartLssCycle[drive];
    if (anchor == kNeverRev) {
        stoppedPosition[drive] = rescale(stoppedPosition[drive]);
        return;
    }
    const int64_t now = static_cast<int64_t>(lssCycle);
    if (now < anchor) return;
    const int64_t pos = rescale(now - anchor);
    // In the first revolution after power-on `now` can be smaller than the
    // new position, and the anchor it would take is negative — which reads as
    // `kNeverRev`, the same limit the spin-up resume has. The angle is left
    // as it was for that one step; nothing moves the head off track 0 that
    // early (the boot's recalibration pushes it against the stop).
    if (now >= pos) anchor = now - pos;
}

// D2S1 v6: the write framing of each captured drive. A rewind restores the
// nibbles and the controller's burst (v4) but left `writeFraming` holding
// the abandoned future: the next flush took the window for a new burst,
// threw the half-framed nibble away and re-framed mid-nibble, so the rest
// of the data field was garbage (bug hunt 2026-11-07).
void DiskIICard::appendFramingTail(std::vector<uint8_t>& out) const
{
    for (int d = 0; d < kDriveCount; ++d) {
        // The media capture's predicate (appendSnapshotState).
        const bool cap = images[d].isLoaded() &&
                         !images[d].isFileWriteProtected() && !images[d].isWoz();
        out.push_back(cap ? 1 : 0);
        if (cap) images[d].appendWriteFraming(out);
    }
}

bool DiskIICard::framingTailFits(const uint8_t* data, std::size_t len)
{
    std::size_t q = 0;
    for (int d = 0; d < kDriveCount; ++d) {
        if (q >= len || data[q] > 1) return false;
        if (data[q++]) {
            if (DiskImage::kWriteFramingBytes > len - q) return false;
            q += DiskImage::kWriteFramingBytes;
        }
    }
    return true;
}

void DiskIICard::loadFramingTail(const uint8_t* data, std::size_t len,
                                 const bool mediaApplied[])
{
    std::size_t q = 0;
    std::copy_n(mediaApplied, kDriveCount, frameTracksApplied_.begin());
    for (int d = 0; d < kDriveCount; ++d) {
        const bool has = data && q < len && data[q++] != 0;
        if (has && mediaApplied[d] &&
            images[d].loadWriteFraming(data + q, DiskImage::kWriteFramingBytes)) {
            q += DiskImage::kWriteFramingBytes;
            continue;
        }
        if (has) q += DiskImage::kWriteFramingBytes;
        if (mediaApplied[d]) images[d].resetWriteFraming();
    }
}
