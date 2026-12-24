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

// Two-phase mount — pins DiskIICard::prepareDisk / installDisk.
//
// The split exists so a UI caller can read and decode a disk image WITHOUT
// holding `stateMutex`, which the CPU worker takes every 4096-cycle chunk and
// the UI thread takes to paint every frame. `insertDisk(drive, path)` gave the
// caller no way to do that: it flushes, reads, decodes and installs in one
// call, so a mount froze the machine and the window together for the length of
// the read (12.8 ms for a 32 MB image on a warm cache, most of a PAL frame).
//
// What needs pinning is not the speed — it is the correctness the split put at
// risk. Phase 1 reads BEFORE phase 2 flushes, which inverts the order
// insertDisk had, and that inversion has exactly one victim: re-inserting a
// file the guest has unsaved writes to. Read first and the prepared image
// holds pre-flush bytes; install it and the guest's writes are silently rolled
// back — the medium reverts, and nothing anywhere reports an error. Case 3 is
// that scenario, and it is the reason installDisk detects the collision and
// re-reads under the lock instead of trusting the prepared image.

#include "TestTempPath.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "MediaFileLock.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

fs::path tmpPath(const std::string& leaf)
{
    return pom2test::tempDir() / leaf;
}

// A raw .nib image: saveDirty writes the nibble buffers back verbatim, so a
// surviving guest write shows up as a byte difference. A .dsk would round-trip
// through the GCR decoder, which repairs the mangled sector from the file's
// own content and would hide exactly what these cases are looking for.
void writeNibImage(const fs::path& p, uint8_t fill)
{
    std::vector<uint8_t> bytes(
        static_cast<std::size_t>(DiskImage::kTracks) *
        DiskImage::kNibblesPerTrack, fill);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
}

std::vector<uint8_t> readFile(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f),
                                std::istreambuf_iterator<char>());
}

// Drive a write through the card's nibble gate, the way the guest would:
// motor on, Q7 high (write), latch valid GCR bytes across a sector's worth of
// track, Q7 low. Same sequence disk_media_state uses.
void dirtyThroughTheCard(DiskIICard& card)
{
    card.deviceSelectRead(0x9);            // motor on
    card.deviceSelectWrite(0xF, 0x00);     // Q7 high → write mode
    for (int i = 0; i < 4000; ++i) {
        card.deviceSelectWrite(0xC, 0x96); // latch a valid GCR nibble
        card.advanceCycles(32);
    }
    card.deviceSelectRead(0xE);            // Q7 low → read mode
}

// Step the head outward. Each magnet transition is a half-track, so two per
// track. Self-verifying: the caller asserts on the resulting track number.
void stepOutTracks(DiskIICard& card, int tracks)
{
    int phase = 0;
    for (int i = 0; i < tracks * 2; ++i) {
        phase = (phase + 1) & 3;
        card.deviceSelectRead(static_cast<uint8_t>(phase * 2 + 1));  // magnet on
        card.advanceCycles(2000);
        card.deviceSelectRead(static_cast<uint8_t>(phase * 2));      // magnet off
        card.advanceCycles(2000);
    }
}

// Bytes of one track inside a .nib file, which stores tracks verbatim and
// back to back.
std::vector<uint8_t> trackSlice(const std::vector<uint8_t>& nib, int track)
{
    const std::size_t n = DiskImage::kNibblesPerTrack;
    const std::size_t at = static_cast<std::size_t>(track) * n;
    if (at + n > nib.size()) return {};
    return std::vector<uint8_t>(nib.begin() + static_cast<std::ptrdiff_t>(at),
                                nib.begin() + static_cast<std::ptrdiff_t>(at + n));
}

// ── 1. prepare + install is equivalent to insertDisk ─────────────────────
void testPrepareThenInstallMounts()
{
    const fs::path img = tmpPath("pom2_two_phase_basic.nib");
    writeNibImage(img, 0xFF);

    DiskIICard card(6);
    DiskImage  prepared;
    std::string error = "not cleared";

    // Phase 1 touches no card state — the point of the split.
    assert(DiskIICard::prepareDisk(img.string(), /*writeBack=*/false,
                                   prepared, error));
    assert(error.empty());
    assert(prepared.isLoaded());
    assert(!card.isDiskLoaded(0) && "phase 1 must not have mounted anything");

    // Phase 2 adopts it.
    assert(card.installDisk(0, std::move(prepared)));
    assert(card.isDiskLoaded(0));
    assert(card.getDiskPath(0) == img.string());

    std::printf("[ OK ] prepare + install mounts the image\n");
    std::error_code ec;
    fs::remove(img, ec);
}

#ifndef _WIN32
std::size_t openDescriptors()
{
    std::error_code ec;
    std::size_t n = 0;
    for (fs::directory_iterator it("/dev/fd", ec), end; !ec && it != end; it.increment(ec)) ++n;
    return n;
}
#endif

// ── 1b. a claim costs nothing once its disk is gone ──────────────────────
// Every mount takes a lock file (MediaFileLock.h): one descriptor in phase 1,
// handed to the drive by the install, closed when the disk leaves — at once,
// or when the `DeferMediaFileReleases` standing for the machine lock ends.
// A thousand inserts and ejects, both ways, must leave as many descriptors
// open as before and no lock file behind.
void testClaimsDoNotLeak()
{
#ifndef _WIN32
    const fs::path a = tmpPath("pom2_two_phase_leak_a.nib");
    const fs::path b = tmpPath("pom2_two_phase_leak_b.nib");
    writeNibImage(a, 0xFF);
    writeNibImage(b, 0xFF);
    {
        DiskIICard card(6);
        const std::size_t before = openDescriptors();
        for (int i = 0; i < 1000; ++i) {
            auto prepared = std::make_unique<DiskImage>();
            std::string error;
            assert(DiskIICard::prepareDisk(((i & 1) ? a : b).string(), false, *prepared, error));
            if (i % 3 == 0) {
                pom2::DeferMediaFileReleases deferred;   // the machine lock's
                assert(card.installDisk(0, std::move(*prepared)));
                if (i % 2 == 0) assert(card.ejectDisk(0));
            } else {
                assert(card.installDisk(0, std::move(*prepared)));
                if (i % 2 == 0) assert(card.ejectDisk(0));
            }
        }
        (void)card.ejectDisk(0);
        const std::size_t after = openDescriptors();
        if (after != before)
            std::printf("descriptors: %zu before, %zu after\n", before, after);
        assert(after == before && "a mount's claim left a descriptor open");
    }
    assert(!pom2::mediaFileLockedElsewhere(a.string()) && !pom2::mediaFileLockedElsewhere(b.string()));
    std::error_code ec;
    for (const fs::path& p : {a, b}) {
        const fs::path lockFile = pom2::detail::mediaLockFileFor(p.string());
        assert(lockFile.empty() || !fs::exists(lockFile, ec));
        fs::remove(p, ec);
    }
    std::printf("[ OK ] 1000 inserts and ejects leave no descriptor and no lock file\n");
#endif
}

// ── 2. the failure paths report rather than half-mount ───────────────────
void testFailurePaths()
{
    DiskIICard  card(6);
    DiskImage   prepared;
    std::string error;

    // A file that is not there fails in phase 1, with a message, and leaves
    // the drive alone.
    assert(!DiskIICard::prepareDisk(tmpPath("pom2_two_phase_absent.nib").string(),
                                    false, prepared, error));
    assert(!error.empty() && "phase 1 failure must say why");
    assert(!card.isDiskLoaded(0));

    // An image that was never prepared is refused by phase 2 rather than
    // installed as an empty medium.
    DiskImage unprepared;
    assert(!card.installDisk(0, std::move(unprepared)));
    assert(!card.isDiskLoaded(0));

    // An out-of-range drive is refused by both halves' shared guard.
    const fs::path img = tmpPath("pom2_two_phase_range.nib");
    writeNibImage(img, 0xFF);
    DiskImage ok;
    assert(DiskIICard::prepareDisk(img.string(), false, ok, error));
    assert(!card.installDisk(7, std::move(ok)));

    std::printf("[ OK ] failure paths report and leave the drive untouched\n");
    std::error_code ec;
    fs::remove(img, ec);
}

// ── 3. THE case: re-inserting a file the guest has written to ────────────
// This is the regression the split could have introduced. Phase 1 reads the
// file while the card still holds unsaved writes to that same file; phase 2
// then flushes them. Installing the prepared image at that point would put the
// pre-flush bytes back and roll the guest's writes away, silently.
void testSameFileWithUnsavedWritesIsNotRolledBack()
{
    const fs::path img = tmpPath("pom2_two_phase_samefile.nib");
    writeNibImage(img, 0xFF);
    const std::vector<uint8_t> pristine = readFile(img);

    DiskIICard card(6);
    card.setWriteBackEnabled(true);
    assert(card.insertDisk(0, img.string()));

    dirtyThroughTheCard(card);
    assert(card.hasUnsavedChanges(0) &&
           "test setup failed: no write reached the media");

    // Phase 1 now reads the file as it is ON DISK — still pristine, because
    // the guest's writes live only in the card's nibble buffers.
    DiskImage   prepared;
    std::string error;
    assert(DiskIICard::prepareDisk(img.string(), /*writeBack=*/true,
                                   prepared, error));

    // Phase 2. installDisk must notice that the outgoing medium is this same
    // file with unsaved changes, flush it, and re-read — not install the
    // stale image it was handed.
    assert(card.installDisk(0, std::move(prepared)));
    assert(card.isDiskLoaded(0));

    // The guest's writes reached the file...
    const std::vector<uint8_t> onDisk = readFile(img);
    assert(onDisk.size() == pristine.size());
    assert(onDisk != pristine &&
           "the guest's writes were rolled back by the two-phase mount");

    // ...and — the assertion that actually discriminates — the medium the card
    // is NOW holding has to be the flushed file, not the stale bytes phase 1
    // captured. Both cases look identical until the guest writes again: the
    // next flush writes the WHOLE mounted medium back, so a stale image
    // silently reverts track 0 to its pristine content.
    //
    // So: step to another track, write there, flush, and check that track 0
    // still carries the first burst. This is precisely the user-visible harm
    // — save a file, re-insert the disk, save a second file, and the first one
    // is gone.
    assert(!card.hasUnsavedChanges(0));
    stepOutTracks(card, 3);
    assert(card.getCurrentTrack(0) == 3 && "test setup failed: head did not step");
    dirtyThroughTheCard(card);
    assert(card.hasUnsavedChanges(0));
    assert(card.flushPendingWrites());

    const std::vector<uint8_t> afterSecondSave = readFile(img);
    assert(trackSlice(afterSecondSave, 0) == trackSlice(onDisk, 0) &&
           "a stale mounted image rolled track 0 back over the guest's writes");
    assert(trackSlice(afterSecondSave, 0) != trackSlice(pristine, 0) &&
           "track 0 lost the first write burst");

    std::printf("[ OK ] same-file re-insert keeps the guest's writes\n");
    std::error_code ec;
    fs::remove(img, ec);
}

// ── 4. a DIFFERENT file still flushes the outgoing medium ────────────────
void testOutgoingMediumIsFlushed()
{
    const fs::path a = tmpPath("pom2_two_phase_out_a.nib");
    const fs::path b = tmpPath("pom2_two_phase_out_b.nib");
    writeNibImage(a, 0xFF);
    writeNibImage(b, 0xAA);
    const std::vector<uint8_t> pristineA = readFile(a);

    DiskIICard card(6);
    card.setWriteBackEnabled(true);
    assert(card.insertDisk(0, a.string()));
    dirtyThroughTheCard(card);
    assert(card.hasUnsavedChanges(0));

    DiskImage   prepared;
    std::string error;
    assert(DiskIICard::prepareDisk(b.string(), true, prepared, error));
    assert(card.installDisk(0, std::move(prepared)));

    assert(card.getDiskPath(0) == b.string());
    assert(readFile(a) != pristineA &&
           "the outgoing medium was dropped without its write-back");

    std::printf("[ OK ] swapping media still flushes the outgoing one\n");
    std::error_code ec;
    fs::remove(a, ec);
    fs::remove(b, ec);
}

// Motor on, Q7 high, and `nibbles` GCR bytes through the legacy gate: a
// write the program is still in the middle of.
void startWriting(DiskIICard& card, int nibbles)
{
    card.deviceSelectRead(0x9);            // motor on
    card.deviceSelectWrite(0xF, 0x00);     // Q7 high → write mode
    for (int i = 0; i < nibbles; ++i) {
        card.deviceSelectWrite(0xC, 0x96);
        card.advanceCycles(32);
    }
}

// ── 5. a disk changed under a write ──────────────────────────────────────
// A drive the controller is writing to (selected, turning, Q7 high) takes
// the new disk, as a person's hands would long after the sector ended: the
// write ends with the change, the outgoing .nib keeps what the head laid
// down, and the incoming disk takes none of the rest of the burst. A change
// in the OTHER drive leaves the write alone.
void testMediumChangeUnderAWrite()
{
    const fs::path a = tmpPath("pom2_two_phase_writing_a.nib");
    const fs::path b = tmpPath("pom2_two_phase_writing_b.nib");
    const fs::path c = tmpPath("pom2_two_phase_writing_c.nib");
    writeNibImage(a, 0xFF);
    writeNibImage(b, 0xAA);
    writeNibImage(c, 0xBB);
    const std::vector<uint8_t> pristineA = readFile(a);
    const std::vector<uint8_t> pristineB = readFile(b);

    DiskIICard card(6);
    card.setWriteBackEnabled(true);
    assert(card.insertDisk(0, a.string()));
    startWriting(card, 200);
    assert(card.writeSessionOpen(0));

    assert(card.insertDisk(1, c.string()));
    assert(card.writeSessionOpen(0) && "a mount in drive 2 ended drive 1's write");

    DiskImage   prepared;
    std::string error;
    assert(DiskIICard::prepareDisk(b.string(), true, prepared, error));
    assert(card.installDisk(0, std::move(prepared)));
    assert(card.getDiskPath(0) == b.string() && !card.writeSessionOpen(0));
    assert(readFile(a) != pristineA && "the outgoing .nib lost the burst");

    // The program's loop goes on to the end of its sector, then drops Q7.
    for (int i = 0; i < 200; ++i) {
        card.deviceSelectWrite(0xC, 0x96);
        card.advanceCycles(32);
    }
    card.deviceSelectRead(0xE);
    assert(!card.driveImage(0).hasUnsavedChanges());
    assert(card.flushPendingWrites());
    assert(readFile(b) == pristineB && "the incoming disk took the rest of the sector");

    std::printf("[ OK ] a disk changed under a write\n");
    std::error_code ec;
    fs::remove(a, ec);
    fs::remove(b, ec);
    fs::remove(c, ec);
}

// ── 6. a sector image saved or ejected under a write ─────────────────────
// A .dsk holds decoded sectors only: the part-written sector does not
// decode, and its save used to be refused (a `.recovered.woz` beside it),
// for good if the write had ended with the eject. It now saves the track as
// it was when the write began, keeps the live one while the write goes on,
// and leaves the drive with the track as the write found it.
void testSectorImageUnderAWrite()
{
    const fs::path d = tmpPath("pom2_two_phase_writing.dsk");
    {
        std::vector<uint8_t> bytes(DiskImage::kBytesPerImage);
        for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<uint8_t>(i * 7);
        std::ofstream f(d, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
    }
    const std::vector<uint8_t> pristine = readFile(d);
    const fs::path recovered = fs::path(d.string() + ".recovered.woz");
    std::error_code ec;
    fs::remove(recovered, ec);

    DiskIICard card(6);
    card.setWriteBackEnabled(true);
    assert(card.insertDisk(0, d.string()));
    startWriting(card, 200);
    assert(card.writeSessionOpen(0) && card.driveImage(0).hasUnsavedChanges());

    assert(card.flushDrive(0) && "a save during the write was refused");
    assert(readFile(d) == pristine && !fs::exists(recovered));
    assert(card.writeSessionOpen(0) && card.driveImage(0).hasUnsavedChanges() &&
           "the save took the live track away from the write");

    assert(card.ejectDisk(0) && "an eject during the write was refused");
    assert(!card.isDiskLoaded(0) && !card.writeSessionOpen(0));
    assert(readFile(d) == pristine && !fs::exists(recovered));

    std::printf("[ OK ] a sector image under a write\n");
    fs::remove(d, ec);
    fs::remove(recovered, ec);
}

// A .dsk of bytes that decode on every track, its sidecar cleared.
fs::path freshSectorImage(const std::string& leaf, fs::path& recovered)
{
    const fs::path d = tmpPath(leaf);
    std::vector<uint8_t> bytes(DiskImage::kBytesPerImage);
    for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<uint8_t>(i * 7);
    std::ofstream f(d, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    recovered = fs::path(d.string() + ".recovered.woz");
    std::error_code ec;
    fs::remove(recovered, ec);
    return d;
}

void keepWriting(DiskIICard& card, int nibbles)
{
    for (int i = 0; i < nibbles; ++i) {
        card.deviceSelectWrite(0xC, 0x96);
        card.advanceCycles(32);
    }
}

// ── 7. a head stepped during the write ───────────────────────────────────
// Q7 stays high across the step: the write tears the track it began on and
// goes on over the next one. Only the first track had a copy, so the save
// of the second was refused. Each track the write reaches now keeps the copy
// the head first found, and both torn tracks go back.
void testSectorImageAfterAHeadStepUnderAWrite()
{
    fs::path recovered;
    const fs::path d = freshSectorImage("pom2_two_phase_stepping.dsk", recovered);
    const std::vector<uint8_t> pristine = readFile(d);

    DiskIICard card(6);
    card.setWriteBackEnabled(true);
    assert(card.insertDisk(0, d.string()));
    startWriting(card, 200);
    stepOutTracks(card, 1);
    assert(card.getCurrentTrack(0) == 1 && card.writeSessionOpen(0));
    keepWriting(card, 200);
    assert(!card.driveImage(0).trackHoldsEverySector(0) &&
           !card.driveImage(0).trackHoldsEverySector(1) &&
           "test setup failed: the write did not tear both tracks");

    assert(card.flushDrive(0) && "a save after the step was refused");
    assert(readFile(d) == pristine && !fs::exists(recovered));
    assert(card.writeSessionOpen(0) &&
           !card.driveImage(0).trackHoldsEverySector(0) &&
           !card.driveImage(0).trackHoldsEverySector(1) &&
           "the save took the live tracks away from the write");

    assert(card.ejectDisk(0) && "an eject after the step was refused");
    assert(readFile(d) == pristine && !fs::exists(recovered));

    std::printf("[ OK ] a head stepped during the write\n");
    std::error_code ec;
    fs::remove(d, ec);
    fs::remove(recovered, ec);
}

// ── 8. a Step Back into the middle of a write ────────────────────────────
// The program has finished its write; the debugger goes back to a frame
// inside it (a rewind restore), and the disk is ejected there. The restore
// used to forget the copy of the track, so the eject was refused on the
// part-written sector. A restore inside the same write keeps it — also
// across an abandoned Step Back that put the present back first.
void testSectorImageAfterAStepBackIntoAWrite()
{
    fs::path recovered;
    const fs::path d = freshSectorImage("pom2_two_phase_stepback.dsk", recovered);
    const std::vector<uint8_t> pristine = readFile(d);

    DiskIICard card(6);
    card.setWriteBackEnabled(true);
    assert(card.insertDisk(0, d.string()));
    startWriting(card, 100);
    std::vector<uint8_t> inside;
    card.appendSnapshotState(inside);       // a rewind frame, mid-sector
    keepWriting(card, 300);
    card.deviceSelectRead(0xE);              // the write ends
    assert(!card.writeSessionOpen(0) && card.driveImage(0).hasUnsavedChanges());
    std::vector<uint8_t> present;
    card.appendSnapshotState(present);

    card.loadSnapshotState(inside.data(), inside.size());
    assert(card.writeSessionOpen(0) && !card.driveImage(0).trackHoldsEverySector(0));
    card.loadSnapshotState(present.data(), present.size());   // abandoned: back
    assert(!card.writeSessionOpen(0));
    card.loadSnapshotState(inside.data(), inside.size());
    assert(card.writeSessionOpen(0));

    assert(card.ejectDisk(0) && "an eject after a Step Back into the write was refused");
    assert(readFile(d) == pristine && !fs::exists(recovered));

    std::printf("[ OK ] a Step Back into the middle of a write\n");
    std::error_code ec;
    fs::remove(d, ec);
    fs::remove(recovered, ec);
}

// ── 9. the other drive selected during the write ─────────────────────────
// Q7 stays high across a drive select: the write ends on drive 1 and goes
// on over drive 2, which had no copy of its track, so a save of drive 2 was
// refused on the sector it was in the middle of. Drive 2 now takes a copy as
// at a Q7 rise. Each drive keeps its own: a Step Back into the part of the
// write that was on drive 1 still finds drive 1's.
void testSectorImageAfterADriveSelectUnderAWrite()
{
    fs::path recovered1, recovered2;
    const fs::path d1 = freshSectorImage("pom2_two_phase_select_1.dsk", recovered1);
    const fs::path d2 = freshSectorImage("pom2_two_phase_select_2.dsk", recovered2);
    const std::vector<uint8_t> pristine1 = readFile(d1);
    const std::vector<uint8_t> pristine2 = readFile(d2);

    DiskIICard card(6);
    card.setWriteBackEnabled(true);
    assert(card.insertDisk(0, d1.string()) && card.insertDisk(1, d2.string()));
    startWriting(card, 100);
    std::vector<uint8_t> onDrive1;
    card.appendSnapshotState(onDrive1);      // a rewind frame, mid-sector on drive 1
    keepWriting(card, 50);
    card.deviceSelectRead(0xB);              // drive 2, Q7 still high
    assert(card.writeSessionOpen(1) && !card.writeSessionOpen(0));
    keepWriting(card, 200);
    assert(!card.driveImage(1).trackHoldsEverySector(0) &&
           "test setup failed: the write did not tear drive 2's track");

    assert(card.flushDrive(1) && "a save of the drive selected during the write was refused");
    assert(readFile(d2) == pristine2 && !fs::exists(recovered2));
    assert(card.writeSessionOpen(1) && !card.driveImage(1).trackHoldsEverySector(0) &&
           "the save took the live track away from the write");

    card.loadSnapshotState(onDrive1.data(), onDrive1.size());
    assert(card.writeSessionOpen(0) && !card.driveImage(0).trackHoldsEverySector(0));
    assert(card.ejectDisk(0) && "a Step Back into the write on drive 1 lost its copy");
    assert(readFile(d1) == pristine1 && !fs::exists(recovered1));
    assert(card.ejectDisk(1) && readFile(d2) == pristine2);

    std::printf("[ OK ] the other drive selected during the write\n");
    std::error_code ec;
    for (const auto& p : {d1, d2, recovered1, recovered2}) fs::remove(p, ec);
}

// A write the way RWTS lays it, nibble for nibble, from where the head is to
// `until`: track 0 of `from`, whose sync and address fields are the mounted
// disk's own and whose data fields hold another disk's bytes. The legacy gate
// writes the slot after the one it stands on.
void writeTrackOf(DiskIICard& card, int drive, const DiskImage& from, int until)
{
    constexpr int n = DiskImage::kNibblesPerTrack;
    card.deviceSelectRead(0x9);              // motor on
    card.deviceSelectWrite(0xF, 0x00);       // Q7 high
    for (int guard = 0; guard < n; ++guard) {
        const int next = (card.getTrackPosition(drive) + 1) % n;
        card.deviceSelectWrite(0xC, from.nibbleAt(0, next));
        card.advanceCycles(32);
        if (next == until) return;
    }
}

// Where the k-th data field (D5 AA AD) of track 0 starts.
int dataField(const DiskImage& img, int k)
{
    for (int i = 1; i + 2 < DiskImage::kNibblesPerTrack; ++i)
        if (img.nibbleAt(0, i) == 0xD5 && img.nibbleAt(0, i + 1) == 0xAA &&
            img.nibbleAt(0, i + 2) == 0xAD && k-- == 0) return i;
    return -1;
}

// A disk of 0xA7 bytes, the source of the sectors these writes complete.
std::unique_ptr<DiskImage> otherDisk(const fs::path& p)
{
    std::vector<uint8_t> bytes(DiskImage::kBytesPerImage, 0xA7);
    std::ofstream(p, std::ios::binary | std::ios::trunc)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    auto img = std::make_unique<DiskImage>();
    assert(img->loadFile(p.string()));
    return img;
}

// The file once saved: one sector of track 0 holds the completed write, every
// other sector — the unfinished one included — what the disk held before.
void assertOneSectorWritten(const std::vector<uint8_t>& file, const std::vector<uint8_t>& pristine)
{
    assert(file.size() == pristine.size());
    int written = 0;
    for (std::size_t s = 0; s < file.size() / 256; ++s) {
        const auto at = static_cast<std::ptrdiff_t>(s * 256);
        if (std::equal(file.begin() + at, file.begin() + at + 256, pristine.begin() + at)) continue;
        assert(s < 16 && std::all_of(file.begin() + at, file.begin() + at + 256,
                                     [](uint8_t b) { return b == 0xA7; }));
        ++written;
    }
    assert(written == 1 && "the completed sector, and only it, reaches the file");
}

// ── 10. the drive deselected in the middle of a sector ───────────────────
// The write completes one sector, then the program selects drive 2 with Q7
// still high, half-way through the next. The head has left drive 1's write:
// the sector it was in the middle of gets back what it held, the completed
// one stays, and drive 1's image saves — it used to be refused with a
// `.recovered.woz` beside it.
void testDeselectCutsTheWrite()
{
    fs::path recovered1, recovered2;
    const fs::path d1 = freshSectorImage("pom2_two_phase_cut_1.dsk", recovered1);
    const fs::path d2 = freshSectorImage("pom2_two_phase_cut_2.dsk", recovered2);
    const fs::path src = tmpPath("pom2_two_phase_cut_src.dsk");
    const auto other = otherDisk(src);
    const std::vector<uint8_t> pristine1 = readFile(d1);
    const std::vector<uint8_t> pristine2 = readFile(d2);

    DiskIICard card(6);
    card.setWriteBackEnabled(true);
    assert(card.insertDisk(0, d1.string()) && card.insertDisk(1, d2.string()));
    writeTrackOf(card, 0, *other, dataField(*other, 1) + 100);
    assert(!card.driveImage(0).trackHoldsEverySector(0) && "test setup failed: nothing torn");
    card.deviceSelectRead(0xB);              // drive 2, Q7 still high
    assert(card.writeSessionOpen(1) && card.driveImage(0).trackHoldsEverySector(0));
    assert(card.flushDrive(0) && "the drive left in the middle of a sector was refused");
    assertOneSectorWritten(readFile(d1), pristine1);
    assert(!fs::exists(recovered1));
    assert(card.ejectDisk(0) && card.ejectDisk(1) && readFile(d2) == pristine2);

    std::printf("[ OK ] the drive deselected in the middle of a sector\n");
    std::error_code ec;
    for (const auto& p : {d1, d2, recovered1, recovered2, src}) fs::remove(p, ec);
}

// ── 11. the spindle stopping in the middle of a sector ───────────────────
// Motor off with Q7 still high: the drive coasts (the save during the coast
// is a save mid-write), then the platter stops under the write. There, and
// not at the motor-off, the unfinished sector gets back what it held; the
// completed one stays. A Step Back to before the stop finds the copy again.
void testSpindleStopCutsTheWrite()
{
    fs::path recovered;
    const fs::path d = freshSectorImage("pom2_two_phase_stop.dsk", recovered);
    const fs::path src = tmpPath("pom2_two_phase_stop_src.dsk");
    const auto other = otherDisk(src);
    const std::vector<uint8_t> pristine = readFile(d);

    DiskIICard card(6);
    card.setWriteBackEnabled(true);
    assert(card.insertDisk(0, d.string()));
    writeTrackOf(card, 0, *other, dataField(*other, 1) + 100);
    card.deviceSelectRead(0x8);              // motor off: the 556 coast begins
    std::vector<uint8_t> coasting;
    card.appendSnapshotState(coasting);      // a rewind frame before the stop
    assert(card.writeSessionOpen(0) && !card.driveImage(0).trackHoldsEverySector(0) &&
           "the motor-off already cut the write");
    card.advanceCycles(3'000'000);           // past the coast: the spindle stops
    assert(!card.isMotorOn() && !card.writeSessionOpen(0));
    assert(card.driveImage(0).trackHoldsEverySector(0));
    assert(card.flushDrive(0) && "the disk the spindle stopped under was refused");
    assertOneSectorWritten(readFile(d), pristine);
    assert(!fs::exists(recovered));

    card.loadSnapshotState(coasting.data(), coasting.size());
    assert(card.writeSessionOpen(0) && !card.driveImage(0).trackHoldsEverySector(0));
    assert(card.ejectDisk(0) && "a Step Back across the stop lost the copy");
    assertOneSectorWritten(readFile(d), pristine);
    assert(!fs::exists(recovered));

    std::printf("[ OK ] the spindle stopping in the middle of a sector\n");
    std::error_code ec;
    for (const auto& p : {d, recovered, src}) fs::remove(p, ec);
}

// ── 12. the program ends its own write in the middle of a sector ─────────
// Q7 dropped by the program half-way through a data field is the program's
// write logic, not the head taken away: the torn sector is the program's, a
// sector image cannot hold it, and its save is still refused, the surface
// saved beside it (DiskImage_WriteBack.cpp, rule 2).
void testProgramEndedWriteStillRefused()
{
    fs::path recovered;
    const fs::path d = freshSectorImage("pom2_two_phase_q7low.dsk", recovered);
    const fs::path src = tmpPath("pom2_two_phase_q7low_src.dsk");
    const auto other = otherDisk(src);
    const std::vector<uint8_t> pristine = readFile(d);

    DiskIICard card(6);
    card.setWriteBackEnabled(true);
    assert(card.insertDisk(0, d.string()));
    writeTrackOf(card, 0, *other, dataField(*other, 1) + 100);
    card.deviceSelectRead(0xE);              // Q7 low: the program ends its write
    assert(!card.writeSessionOpen(0) && !card.driveImage(0).trackHoldsEverySector(0));
    assert(!card.flushDrive(0) && "a sector the program tore was saved");
    assert(readFile(d) == pristine && fs::exists(recovered));
    card.setWriteBackEnabled(false);
    assert(card.ejectDisk(0));

    std::printf("[ OK ] a write the program ends mid-sector is still refused\n");
    std::error_code ec;
    for (const auto& p : {d, recovered, src}) fs::remove(p, ec);
}

// Track 0 of `d` turned `shift` nibbles round: every address field and data
// field moved, the source of a write that lays a new layout (a format, a
// nibble copier).
std::unique_ptr<DiskImage> rewrittenTrack(const fs::path& d, int shift)
{
    auto base = std::make_unique<DiskImage>();
    assert(base->loadFile(d.string()));
    auto img = std::make_unique<DiskImage>();
    assert(img->loadFile(d.string()));
    for (int i = 0; i < DiskImage::kNibblesPerTrack; ++i)
        img->writeNibbleAt(0, i, base->nibbleAt(0, (i + shift) % DiskImage::kNibblesPerTrack));
    return img;
}

// Where the k-th address field (D5 AA 96) of track 0 starts.
int addressField(const DiskImage& img, int k)
{
    for (int i = 0; i + 2 < DiskImage::kNibblesPerTrack; ++i)
        if (img.nibbleAt(0, i) == 0xD5 && img.nibbleAt(0, i + 1) == 0xAA &&
            img.nibbleAt(0, i + 2) == 0x96 && k-- == 0) return i;
    return -1;
}

// ── 13. a format cut in the middle of a sector ───────────────────────────
// The write lays address fields too, one sector further round than the old
// ones. Put back from the old track after the last NEW address field, the
// old data field of the sector before it would sit under the new label and
// decode as that sector, the wrong bytes saved without a word. A track whose
// address fields the write changed goes back whole, as the write found it.
void testFormatCutGoesBackWhole()
{
    fs::path recovered1, recovered2;
    const fs::path d1 = freshSectorImage("pom2_two_phase_format_1.dsk", recovered1);
    const fs::path d2 = freshSectorImage("pom2_two_phase_format_2.dsk", recovered2);
    const std::vector<uint8_t> pristine = readFile(d1);
    auto probe = std::make_unique<DiskImage>();
    assert(probe->loadFile(d1.string()));
    const int spacing = addressField(*probe, 1) - addressField(*probe, 0);
    const auto layout = rewrittenTrack(d1, spacing);

    DiskIICard card(6);
    card.setWriteBackEnabled(true);
    assert(card.insertDisk(0, d1.string()) && card.insertDisk(1, d2.string()));
    writeTrackOf(card, 0, *layout, dataField(*layout, 2) + 100);
    card.deviceSelectRead(0xB);              // drive 2, Q7 still high: the cut
    assert(card.driveImage(0).trackHoldsEverySector(0));
    assert(card.flushDrive(0));
    assert(readFile(d1) == pristine && "a sector went to the file under another's label");
    assert(!fs::exists(recovered1));
    assert(card.ejectDisk(0) && card.ejectDisk(1));

    std::printf("[ OK ] a format cut in the middle of a sector goes back whole\n");
    std::error_code ec;
    for (const auto& p : {d1, d2, recovered1, recovered2}) fs::remove(p, ec);
}

// ── 14. a torn data field that passes its checksum ───────────────────────
// The new data differs from the old in the first byte only; the write is cut
// 200 nibbles into the field, past that byte's two nibbles. Old and new agree
// from there on, so the 6-and-2 chain and its checksum come out right: the
// torn field DECODES. Whether a sector is unfinished is read off the write
// (where it stopped), not off what happens to decode, so it gets back what
// it held all the same.
void testTornFieldThatDecodesStillGoesBack()
{
    fs::path recovered1, recovered2;
    const fs::path d1 = freshSectorImage("pom2_two_phase_lucky_1.dsk", recovered1);
    const fs::path d2 = freshSectorImage("pom2_two_phase_lucky_2.dsk", recovered2);
    const std::vector<uint8_t> pristine = readFile(d1);
    const fs::path src = tmpPath("pom2_two_phase_lucky_src.dsk");
    {
        std::vector<uint8_t> bytes = pristine;
        for (int sector = 0; sector < 16; ++sector) bytes[static_cast<std::size_t>(sector) * 256] ^= 0x80;
        std::ofstream(src, std::ios::binary | std::ios::trunc)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    auto other = std::make_unique<DiskImage>();
    assert(other->loadFile(src.string()));

    DiskIICard card(6);
    card.setWriteBackEnabled(true);
    assert(card.insertDisk(0, d1.string()) && card.insertDisk(1, d2.string()));
    writeTrackOf(card, 0, *other, dataField(*other, 0) + 3 + 200);
    assert(card.driveImage(0).trackHoldsEverySector(0) &&
           "test setup failed: the torn field does not decode");
    card.deviceSelectRead(0xB);              // the cut
    assert(card.flushDrive(0));
    assert(readFile(d1) == pristine && "an unfinished sector reached the file because it decoded");
    assert(card.ejectDisk(0) && card.ejectDisk(1));

    std::printf("[ OK ] a torn data field that decodes still gets back what it held\n");
    std::error_code ec;
    for (const auto& p : {d1, d2, recovered1, recovered2, src}) fs::remove(p, ec);
}

// ── 15. a Step Back into the coast after a COMPLETED sector ──────────────
// The program writes a whole sector (its epilogue laid), then switches the
// motor off with Q7 still high: the drive coasts, the spindle stops, and the
// completed sector stays. The debugger goes back to a frame in the coast and
// the disk is ejected there. The new data differ from the old in the first
// byte only, so the last nibble the write CHANGED sits early in the field:
// read as where the write stopped, it made the completed sector look
// unfinished, and the eject put the old one back — the program's save lost.
void testStepBackIntoCoastKeepsCompletedSector()
{
    fs::path recovered1;
    const fs::path d1 = freshSectorImage("pom2_two_phase_coast_done.dsk", recovered1);
    const std::vector<uint8_t> pristine = readFile(d1);
    const fs::path src = tmpPath("pom2_two_phase_coast_done_src.dsk");
    std::vector<uint8_t> wanted = pristine;
    wanted[0] ^= 0x80;   // track 0, sector 0, its first byte
    std::ofstream(src, std::ios::binary | std::ios::trunc)
        .write(reinterpret_cast<const char*>(wanted.data()), static_cast<std::streamsize>(wanted.size()));
    auto other = std::make_unique<DiskImage>();
    assert(other->loadFile(src.string()));
    // Sector 0's data field of track 0 (the first one: DOS order, the first
    // data field of the raw track is physical sector 0 = logical 0).
    const int field = dataField(*other, 0);
    const int epilogueDone = field + 3 + 342 + 1 + 3 + 1;   // DE AA EB, then one sync byte

    DiskIICard card(6);
    card.setWriteBackEnabled(true);
    assert(card.insertDisk(0, d1.string()));
    writeTrackOf(card, 0, *other, epilogueDone);
    card.deviceSelectRead(0x8);              // motor off, Q7 still high: the coast
    std::vector<uint8_t> coasting;
    card.appendSnapshotState(coasting);      // a rewind frame in the coast
    card.advanceCycles(3'000'000);           // the spindle stops under the write
    assert(!card.writeSessionOpen(0));
    assert(card.flushDrive(0));
    const std::vector<uint8_t> saved = readFile(d1);
    assert(saved == wanted && "test setup failed: the completed sector did not reach the file");

    card.loadSnapshotState(coasting.data(), coasting.size());
    assert(card.writeSessionOpen(0));
    assert(card.ejectDisk(0));
    assert(readFile(d1) == wanted && "a Step Back into the coast rolled a completed sector back");
    assert(!fs::exists(recovered1));

    std::printf("[ OK ] a Step Back into the coast keeps a completed sector\n");
    std::error_code ec;
    for (const auto& p : {d1, recovered1, src}) fs::remove(p, ec);
}

} // namespace

int main()
{
    testPrepareThenInstallMounts();
    testClaimsDoNotLeak();
    testFailurePaths();
    testSameFileWithUnsavedWritesIsNotRolledBack();
    testOutgoingMediumIsFlushed();
    testMediumChangeUnderAWrite();
    testSectorImageUnderAWrite();
    testSectorImageAfterAHeadStepUnderAWrite();
    testSectorImageAfterAStepBackIntoAWrite();
    testSectorImageAfterADriveSelectUnderAWrite();
    testDeselectCutsTheWrite();
    testSpindleStopCutsTheWrite();
    testProgramEndedWriteStillRefused();
    testFormatCutGoesBackWhole();
    testTornFieldThatDecodesStillGoesBack();
    testStepBackIntoCoastKeepsCompletedSector();
    std::printf("two_phase_mount: all assertions passed\n");
    return 0;
}
