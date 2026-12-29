// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Three ways a mounted 5.25" image used to lose data under a success message,
// and the behaviour that replaces each (DiskImage_WriteBack.cpp,
// MediaAutosave.h "External change", DiskImage::integrityWarning) — plus the
// files POM2 writes beside an image (a diverted copy, a recovery copy), which
// are checked the same way and held by their mount (2026-12-01):
//
//   1. the image file changed by another program while mounted — the commit
//      replaced it (and, for a sector format, mixed the two states);
//   2. a damaged WOZ — refused outright on a CRC mismatch, mounted WRITABLE
//      with track records silently skipped, and stamped CRC 0 on save;
//   3. a dirty track of which some sectors no longer decode — the good ones
//      were written, the bad ones kept the file's old bytes, "Saved".
//
// Each fix was disabled in turn (2026-11-05) and this test failed every time:
// never divert, trust the file time alone, accept a partly decoded track,
// forget the damaged track records.

#include "TestTempPath.h"
#include "DiskImage.h"
#include "MediaAutosave.h"
#include "MediaNotch.h"
#include "SyncGapWrite.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <vector>
#if !defined(_WIN32)
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

int failures = 0;
#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
            ++failures;                                                    \
        }                                                                  \
    } while (0)

fs::path workDir()
{
    static const fs::path dir = [] {
        fs::path d = pom2test::tempDir() /
                     ("pom2_media_external_change_" + std::to_string(std::rand()));
        fs::remove_all(d);
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

std::vector<uint8_t> pattern(uint8_t seed)
{
    std::vector<uint8_t> bytes(DiskImage::kBytesPerImage);
    for (std::size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = static_cast<uint8_t>((i * 13 + seed) & 0xFF);
    return bytes;
}

void writeFile(const fs::path& p, const std::vector<uint8_t>& bytes)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
}

std::vector<uint8_t> readFile(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {});
}

/// An external rewrite, with a modification time that cannot collide with the
/// mount's even on a file system that keeps whole seconds.
void rewriteExternally(const fs::path& p, const std::vector<uint8_t>& bytes)
{
    writeFile(p, bytes);
    fs::last_write_time(p, fs::last_write_time(p) + std::chrono::seconds(5));
}

void rewriteKeepingStamp(const fs::path& p, const std::vector<uint8_t>& bytes)
{
    const auto time = fs::last_write_time(p);
    CHECK(fs::file_size(p) == bytes.size());
    writeFile(p, bytes);
    fs::last_write_time(p, time);
    CHECK(fs::last_write_time(p) == time);
}

/// A guest write that changes no SECTOR: one sync byte in the middle of a gap
/// becomes $FE. The track is dirty and every sector still decodes to the
/// bytes the file holds. (An unchanged nibble would not dirty the track.)
void touchTrack(DiskImage& img, int track)
{
    if (pom2test::writeInSyncGap(img, track) >= 0) return;
    std::printf("FAIL: no sync gap on track %d\n", track);
    ++failures;
}

std::unique_ptr<DiskImage> mount(const fs::path& p)
{
    auto img = std::make_unique<DiskImage>();   // 242 KB: never on the stack
    img->setWriteBackEnabled(true);
    if (!img->loadFile(p.string())) {
        std::printf("FAIL: cannot load %s: %s\n", p.string().c_str(),
                    img->getLastError().c_str());
        ++failures;
    }
    img->setWriteBackEnabled(true);
    return img;
}

std::vector<fs::path> siblings(const fs::path& image, const std::string& marker)
{
    std::vector<fs::path> out;
    for (const auto& e : fs::directory_iterator(image.parent_path())) {
        const std::string name = e.path().filename().string();
        if (name.rfind(image.stem().string(), 0) == 0 &&
            name.find(marker) != std::string::npos)
            out.push_back(e.path());
    }
    return out;
}

bool commit(DiskImage& img, std::string& error, std::string& divertedTo)
{
    DiskImage::PendingWriteBack pending;
    if (!img.takeWriteBack(pending)) { error = img.getLastError(); return false; }
    return DiskImage::commitWriteBack(std::move(pending), error, &divertedTo);
}

/// Whether a live mount holds `f` as one of its side files (MediaAutosave.h:
/// a diverted copy, a recovery copy) — what "one image, one drive" refuses.
bool heldByAMount(const fs::path& f)
{
    for (const std::string& s : pom2::heldMediaSideFiles()) {
        std::error_code ec;
        if (fs::equivalent(fs::path(s), f, ec) && !ec) return true;
    }
    return false;
}

/// Break ONE data field of `track`: a byte that is not a 6-and-2 nibble in
/// the middle of the first data field. Returns the field's index, or -1.
int breakOneSector(DiskImage& img, int track)
{
    for (int i = 0; i + 2 < DiskImage::kNibblesPerTrack; ++i)
        if (img.nibbleAt(track, i) == 0xD5 && img.nibbleAt(track, i + 1) == 0xAA &&
            img.nibbleAt(track, i + 2) == 0xAD) {
            img.writeNibbleAt(track, i + 100, 0x80);
            return i;
        }
    std::printf("FAIL: no data field on track %d\n", track);
    ++failures;
    return -1;
}

// ── 1. External change ──────────────────────────────────────────────────────

void externalChangeDivertsSectorImage()
{
    const fs::path p = workDir() / "ext.dsk";
    const auto mounted = pattern(7), external = pattern(99);
    writeFile(p, mounted);
    auto img = mount(p);

    rewriteExternally(p, external);          // another program wrote the file
    touchTrack(*img, 5);                     // …and the guest wrote track 5

    std::string error, diverted;
    CHECK(commit(*img, error, diverted));
    CHECK(!diverted.empty());
    // The file is exactly what the other program left: no track of the
    // guest's was laid over it.
    CHECK(readFile(p) == external);
    // The guest's COMPLETE disk is in the sibling — every track, not only the
    // dirty one over a foreign base.
    CHECK(!diverted.empty() && readFile(diverted) == mounted);
    CHECK(fs::path(diverted).extension() == ".dsk");

    // Sticky: the next commit of this mount goes to the same sibling.
    touchTrack(*img, 9);
    std::string diverted2;
    CHECK(commit(*img, error, diverted2));
    CHECK(diverted2 == diverted);
    CHECK(readFile(p) == external);
    CHECK(siblings(p, ".guest-").size() == 1);
}

void untouchedFileIsWrittenInPlace()
{
    const fs::path p = workDir() / "plain.dsk";
    writeFile(p, pattern(7));
    auto img = mount(p);
    std::string error, diverted;

    touchTrack(*img, 5);
    CHECK(commit(*img, error, diverted));
    CHECK(diverted.empty());
    // A second commit sees the file THIS process wrote, not a stranger's.
    touchTrack(*img, 6);
    CHECK(commit(*img, error, diverted));
    CHECK(diverted.empty());
    CHECK(siblings(p, ".guest-").empty());
    CHECK(readFile(p) == pattern(7));
}

/// A sector image whose file is deleted while it is mounted is written again
/// whole, as a WOZ, a .nib and a 3.5" are (owner, 2026-12-17): it used to
/// pre-fill from the missing file and fail every retry until the rescue copy.
void vanishedSectorImageIsWrittenAgain()
{
    const fs::path p = workDir() / "vanished.dsk";
    writeFile(p, pattern(23));
    auto img = mount(p);
    fs::remove(p);                           // gone from under the mount
    touchTrack(*img, 5);

    std::string error, diverted;
    CHECK(commit(*img, error, diverted));
    CHECK(error.empty());
    CHECK(diverted.empty());
    CHECK(fs::exists(p) && readFile(p) == pattern(23));
    CHECK(siblings(p, ".guest-").empty());

    // The next commit sees the file this process wrote, not a stranger's.
    touchTrack(*img, 6);
    CHECK(commit(*img, error, diverted));
    CHECK(diverted.empty());
    CHECK(readFile(p) == pattern(23));
}

#if !defined(_WIN32)
/// "Gone" is NOTHING at the image's name. A FIFO put there is something
/// `stampMediaFile` cannot stamp, as a missing file cannot — and the
/// 2026-12-17 rule took both for "gone" and renamed the guest's disk over the
/// FIFO. It is no file this process recognises: the commit diverts (or
/// fails), and the FIFO stays (bug hunt 2026-12-22).
void fifoAtTheImagePathIsNeverReplaced()
{
    const fs::path p = workDir() / "fifo.dsk";
    writeFile(p, pattern(31));
    auto img = mount(p);
    fs::remove(p);
    if (::mkfifo(p.c_str(), 0600) != 0) {
        std::printf("FAIL: mkfifo %s\n", p.string().c_str());
        ++failures;
        return;
    }
    touchTrack(*img, 5);

    std::string error, diverted;
    const bool ok = commit(*img, error, diverted);
    CHECK(!ok || !diverted.empty());                 // diverted, or refused
    CHECK(fs::is_fifo(fs::symlink_status(p)));       // the FIFO is still there
    if (ok) CHECK(readFile(diverted) == pattern(31));
    img.reset();
    std::error_code ec;
    fs::remove(p, ec);
}

/// A dangling link whose target file is missing in a directory that exists:
/// gone, written again whole THROUGH the link (resolveReplaceTarget), the
/// link left a link.
void danglingLinkTargetIsWrittenAgain()
{
    const fs::path real = workDir() / "linked-real.dsk";
    const fs::path link = workDir() / "linked.dsk";
    writeFile(real, pattern(37));
    fs::create_symlink(real.filename(), link);
    auto img = mount(link);
    fs::remove(real);                                // the link now dangles
    touchTrack(*img, 5);

    std::string error, diverted;
    CHECK(commit(*img, error, diverted));
    CHECK(diverted.empty());
    CHECK(fs::is_symlink(fs::symlink_status(link)));
    CHECK(fs::exists(real) && readFile(real) == pattern(37));
}
#endif

void externalChangeKeepingStampDiverts()
{
    const fs::path p = workDir() / "kept-stamp.dsk";
    const auto mounted = pattern(19), external = pattern(103);
    writeFile(p, mounted);
    auto img = mount(p);
    rewriteKeepingStamp(p, external);
    touchTrack(*img, 5);
    std::string error, diverted;
    CHECK(commit(*img, error, diverted));
    CHECK(readFile(p) == external);
    CHECK(!diverted.empty() && readFile(diverted) == mounted);
}

void explicitSaveReportsTheDiversion()
{
    const fs::path p = workDir() / "explicit.dsk";
    const auto mounted = pattern(17), external = pattern(101);
    writeFile(p, mounted);
    auto img = mount(p);
    CHECK(img->persistedPath() == p.string());
    rewriteExternally(p, external);
    touchTrack(*img, 5);
    CHECK(img->saveDirty());
    CHECK(!img->hasUnsavedChanges());
    const auto copies = siblings(p, ".guest-");
    CHECK(copies.size() == 1);
    CHECK(readFile(p) == external);
    if (copies.size() != 1) return;
    CHECK(readFile(copies.front()) == mounted);
    // What a remount opens — a slot rebuild, the next launch, a session's
    // reopen — is the guest's disk, not the file the other program wrote.
    CHECK(img->getPath() == p.string());
    CHECK(img->persistedPath() == copies.front().string());
    const auto status = img->persistence();
    CHECK(status.state == "diverted");
    CHECK(status.error.find(copies.front().string()) != std::string::npos);

    // Explicit flushes and a later clean save must keep naming the copy.
    touchTrack(*img, 9);
    CHECK(img->saveDirty());
    CHECK(img->saveDirty());
    CHECK(img->persistence().state == "diverted");
    CHECK(img->persistence().error.find(copies.front().string()) != std::string::npos);
    CHECK(siblings(p, ".guest-").size() == 1);
    CHECK(readFile(p) == external);
}

void touchedButIdenticalFileIsNotAChange()
{
    const fs::path p = workDir() / "touched.dsk";
    writeFile(p, pattern(7));
    auto img = mount(p);
    // Same bytes, new time: a `touch`, a backup tool, a restore over itself.
    fs::last_write_time(p, fs::last_write_time(p) + std::chrono::seconds(30));
    touchTrack(*img, 5);
    std::string error, diverted;
    CHECK(commit(*img, error, diverted));
    CHECK(diverted.empty());
    CHECK(siblings(p, ".guest-").empty());
}

void twoMountsOfOneImageDoNotDivertEachOther()
{
    const fs::path p = workDir() / "shared.dsk";
    writeFile(p, pattern(7));
    auto a = mount(p), b = mount(p);
    std::string error, diverted;
    touchTrack(*a, 3);
    CHECK(commit(*a, error, diverted));
    CHECK(diverted.empty());
    touchTrack(*b, 4);                       // B's file was last written by A
    CHECK(commit(*b, error, diverted));
    CHECK(diverted.empty());
}

void autosaveReportsTheDiversion()
{
    // The state machine must say "diverted", with the sibling in the text —
    // not "saved", which is what a successful commit used to mean.
    pom2::MediaAutosave autosave;
    struct Done : pom2::MediaCommitOperation {
        pom2::MediaCommitResult r;
        bool ready() const override { return true; }
        pom2::MediaCommitResult wait() override { return r; }
    };
    struct Exec : pom2::MediaCommitExecutor {
        std::shared_ptr<pom2::MediaCommitOperation>
        submit(std::function<pom2::MediaCommitResult()> work) override {
            auto op = std::make_shared<Done>();
            op->r = work();
            return op;
        }
    } exec;
    autosave.start(exec, [] {
        pom2::MediaCommitResult r;
        r.ok = true;
        r.divertedTo = "/tmp/x.guest-1.dsk";
        return r;
    });
    CHECK(autosave.collect("test"));
    pom2::MediumPersistence p;
    autosave.describe(p, /*loaded=*/true, /*dirty=*/false, /*enabled=*/true);
    CHECK(p.state == "diverted");
    CHECK(p.error.find("x.guest-1.dsk") != std::string::npos);
}

// The sibling a diverted mount saves to is a file like any other: another
// program may rewrite it while the mount lives. Every commit used to replace
// it whole, unchecked (bug hunt 2026-12-01). Now: left alone, and the mount
// carries on in a fresh sibling — which it holds, so no other drive can mount
// it meanwhile.
void changedSiblingIsLeftAlone()
{
    const fs::path p = workDir() / "sibling.dsk";
    const auto mounted = pattern(41), external = pattern(43), stranger = pattern(45);
    writeFile(p, mounted);
    auto img = mount(p);
    rewriteExternally(p, external);
    touchTrack(*img, 5);
    std::string error, first;
    CHECK(commit(*img, error, first));
    CHECK(!first.empty());
    CHECK(heldByAMount(first));                // the mount's own, while it lives

    rewriteKeepingStamp(first, stranger);    // somebody edits the copy, keeping its stamp
    touchTrack(*img, 9);
    std::string second;
    CHECK(commit(*img, error, second));
    CHECK(!second.empty() && second != first);
    CHECK(readFile(first) == stranger);        // left as that program wrote it
    CHECK(!second.empty() && readFile(second) == mounted);
    CHECK(readFile(p) == external);
    CHECK(heldByAMount(second));
    CHECK(!heldByAMount(first));               // abandoned: that program's file now
    // Sticky again, on the new copy.
    touchTrack(*img, 11);
    std::string third;
    CHECK(commit(*img, error, third));
    CHECK(third == second);

    img.reset();                               // ejected: the copies are free
    CHECK(!heldByAMount(first) && !heldByAMount(second));
}

// Write-protecting the copy (the Disk Library's notch) moves neither its time
// nor its size, so it read as untouched, and the next save replaced it — the
// atomic replace even carried the read-only mode onto the new contents. The
// notch is the disk's: the copy is left alone like a stranger's.
void notchedSiblingIsNeverRewritten()
{
    const fs::path p = workDir() / "notched.dsk";
    writeFile(p, pattern(51));
    auto img = mount(p);
    rewriteExternally(p, pattern(53));
    touchTrack(*img, 5);
    std::string error, first;
    CHECK(commit(*img, error, first));
    CHECK(!first.empty());
    if (first.empty()) return;
    // Set back an hour first (Windows sets no time on a read-only file): a
    // rewrite would move it.
    fs::last_write_time(first, fs::last_write_time(first) - std::chrono::hours(1));
    const auto firstTime = fs::last_write_time(first);
    std::error_code ec;
    fs::permissions(first, fs::perms::owner_write | fs::perms::group_write |
                               fs::perms::others_write,
                    fs::perm_options::remove, ec);
    // A process that may write anything (root) sees no notch: nothing to pin.
    const bool notched = !ec && pom2::mediaFileIsReadOnly(first);
    touchTrack(*img, 9);
    std::string second;
    CHECK(commit(*img, error, second));
    if (notched) {
        CHECK(!second.empty() && second != first);
        CHECK(fs::last_write_time(first) == firstTime);   // never rewritten
        CHECK(!second.empty() && readFile(second) == pattern(51));
        CHECK(!heldByAMount(first));
    } else {
        // Said, so a run as root does not pass for a run that checked it.
        std::printf("note: this process writes read-only files; the notched copy is not checked\n");
    }
    fs::permissions(first, fs::perms::owner_write, fs::perm_options::add, ec);
}

// ── 2. Damaged WOZ ──────────────────────────────────────────────────────────

std::vector<uint8_t> soundWoz()
{
    const fs::path p = workDir() / "source.dsk";
    writeFile(p, pattern(31));
    auto img = mount(p);
    std::vector<DiskImage::TrackBuffer> surface(DiskImage::kTracks);
    for (int t = 0; t < DiskImage::kTracks; ++t)
        for (int i = 0; i < DiskImage::kNibblesPerTrack; ++i)
            surface[static_cast<std::size_t>(t)][static_cast<std::size_t>(i)] =
                img->nibbleAt(t, i);
    return DiskImage::buildWozFromSurface(surface, /*thirteenSector=*/false);
}

void restampCrc(std::vector<uint8_t>& woz)
{
    const uint32_t crc = DiskImage::wozCrc32(woz.data() + 12, woz.size() - 12);
    for (int i = 0; i < 4; ++i)
        woz[8 + static_cast<std::size_t>(i)] = static_cast<uint8_t>(crc >> (8 * i));
}

void soundWozMountsWritableAndMatchesItsSource()
{
    const fs::path src = workDir() / "source.dsk";
    const fs::path p = workDir() / "sound.woz";
    writeFile(p, soundWoz());
    auto woz = mount(p);
    auto dsk = mount(src);
    CHECK(woz->isLoaded() && woz->isWoz());
    CHECK(woz->integrityWarning().empty());
    CHECK(!woz->isFileWriteProtected());
    // The builder is lossless: the WOZ reads back the very bit stream the
    // nibble image serves, on every track.
    for (int t = 0; t < DiskImage::kTracks; ++t) {
        const int n = dsk->trackBitLength(t * 4);
        CHECK(woz->trackBitLength(t * 4) == n);
        int diff = 0;
        for (int i = 0; i < n; ++i)
            if (woz->bitAt(t * 4, i) != dsk->bitAt(t * 4, i)) ++diff;
        CHECK(diff == 0);
    }
}

void crcMismatchMountsReadOnly()
{
    const fs::path p = workDir() / "badcrc.woz";
    auto woz = soundWoz();
    woz[2000] ^= 0x10;                       // one flipped bit in track data
    writeFile(p, woz);
    auto img = mount(p);
    CHECK(img->isLoaded());                  // it used to be refused outright
    CHECK(img->integrityWarning().find("CRC32") != std::string::npos);
    CHECK(img->isFileWriteProtected());
    CHECK(img->isWriteProtected());
    // …and nothing is ever written back over the damage.
    DiskImage::PendingWriteBack pending;
    CHECK(img->takeWriteBack(pending) && !pending.valid);
}

void unreadableTrackRecordMountsReadOnly()
{
    const fs::path p = workDir() / "badtrk.woz";
    auto woz = soundWoz();
    // TRK record of track 3 (index 3, at 256 + 3*8): keep its start block and
    // bit count, zero its block count — a half-filled record.
    woz[256 + 3 * 8 + 2] = 0;
    woz[256 + 3 * 8 + 3] = 0;
    restampCrc(woz);                         // the CRC is fine; the table is not
    writeFile(p, woz);
    auto img = mount(p);
    CHECK(img->isLoaded());
    CHECK(img->integrityWarning().find("unreadable") != std::string::npos);
    CHECK(img->integrityWarning().find("3.00") != std::string::npos);
    CHECK(img->isFileWriteProtected());      // it used to mount writable
}

// A TRK record whose track data starts inside the TRK table (start block 1
// or 2: bytes 512-1535, the table being 256-1535) read as it was and mounted
// WRITABLE, so a guest write spliced its bits over TRK records; two records
// sharing data wrote each other's track (bug hunt 2026-12-01). They still
// read — the file is not refused — but the image is held read-only, as the
// 3.5" loader already did.
void trackDataOverTheTrkTableMountsReadOnly()
{
    const fs::path p = workDir() / "overtable.woz";
    auto woz = soundWoz();
    woz[256 + 3 * 8 + 0] = 2;                  // track 3's data at block 2
    woz[256 + 3 * 8 + 1] = 0;
    restampCrc(woz);
    writeFile(p, woz);
    auto img = mount(p);
    CHECK(img->isLoaded());
    CHECK(img->integrityWarning().find("TRK table") != std::string::npos);
    CHECK(img->isFileWriteProtected());
    CHECK(img->trackBitLength(3 * 4) > 0);     // still read, as before
    DiskImage::PendingWriteBack pending;
    CHECK(img->takeWriteBack(pending) && !pending.valid);
}

void overlappingTrackRecordsMountReadOnly()
{
    const fs::path p = workDir() / "overlap.woz";
    auto woz = soundWoz();
    // Track 4's record points at track 3's data.
    woz[256 + 4 * 8 + 0] = woz[256 + 3 * 8 + 0];
    woz[256 + 4 * 8 + 1] = woz[256 + 3 * 8 + 1];
    restampCrc(woz);
    writeFile(p, woz);
    auto img = mount(p);
    CHECK(img->isLoaded());
    CHECK(img->integrityWarning().find("another record") != std::string::npos);
    CHECK(img->isFileWriteProtected());
    // …while the sound image it came from stays writable.
    const fs::path q = workDir() / "notoverlap.woz";
    writeFile(q, soundWoz());
    auto sound = mount(q);
    CHECK(sound->integrityWarning().empty() && !sound->isFileWriteProtected());
}

// ── 3. A track that no longer fits the format ───────────────────────────────

void partlyDecodableTrackIsRefusedAndRecovered()
{
    const fs::path p = workDir() / "partial.dsk";
    const auto original = pattern(7);
    writeFile(p, original);
    auto img = mount(p);

    // Break ONE data field of track 5: find the first data prologue and put
    // a byte that is not a 6-and-2 nibble in the middle of the field.
    int at = -1;
    for (int i = 0; i + 2 < DiskImage::kNibblesPerTrack; ++i)
        if (img->nibbleAt(5, i) == 0xD5 && img->nibbleAt(5, i + 1) == 0xAA &&
            img->nibbleAt(5, i + 2) == 0xAD) { at = i; break; }
    CHECK(at >= 0);
    img->writeNibbleAt(5, at + 100, 0x80);

    std::string error, diverted;
    CHECK(!commit(*img, error, diverted));   // it used to be "Saved 1 track"
    CHECK(error.find("no longer decodes") != std::string::npos);
    // All or nothing: not one byte of the file moved.
    CHECK(readFile(p) == original);
    CHECK(img->hasUnsavedChanges());         // the guest's work is still owed

    // The surface is on disk anyway, as a WOZ that mounts and reads the same.
    const fs::path recovered = p.string() + ".recovered.woz";
    CHECK(fs::exists(recovered));
    CHECK(error.find(recovered.filename().string()) != std::string::npos);
    if (fs::exists(recovered)) {
        auto woz = mount(recovered);
        CHECK(woz->isLoaded() && woz->integrityWarning().empty());
        const int n = img->trackBitLength(5 * 4);
        CHECK(woz->trackBitLength(5 * 4) == n);
        int diff = 0;
        for (int i = 0; i < n; ++i)
            if (woz->bitAt(5 * 4, i) != img->bitAt(5 * 4, i)) ++diff;
        CHECK(diff == 0);
    }

    // The guest repairs the sector: the image itself is written again.
    const uint8_t good = [&] {
        auto fresh = mount(p);
        return fresh->nibbleAt(5, at + 100);
    }();
    img->writeNibbleAt(5, at + 100, good);
    CHECK(commit(*img, error, diverted));
    CHECK(diverted.empty());
    CHECK(readFile(p) == original);
}

// Rule 3's copy is the mount's own side file. It used to be replaced on every
// retry with no check, and could be mounted in another drive meanwhile (the
// refusal said it "mounts as it is"): that drive saved into it, and the next
// retry here put the old surface back over its work (bug hunt 2026-12-01).
void recoveryCopyIsTheMountsOwn()
{
    const fs::path p = workDir() / "held.dsk";
    const auto original = pattern(7);
    writeFile(p, original);
    // A file this mount did not write already holds the first name — a
    // leftover of an earlier run, another drive's: never replaced.
    const fs::path first = p.string() + ".recovered.woz";
    const std::vector<uint8_t> leftover(1000, 0x5A);
    writeFile(first, leftover);

    auto img = mount(p);
    CHECK(breakOneSector(*img, 5) >= 0);
    std::string error, diverted;
    CHECK(!commit(*img, error, diverted));
    CHECK(readFile(first) == leftover);
    const fs::path second = p.string() + ".recovered.2.woz";
    CHECK(fs::exists(second));
    CHECK(error.find(second.filename().string()) != std::string::npos);
    CHECK(heldByAMount(second));
    CHECK(!heldByAMount(first));
    CHECK(readFile(p) == original);

    // A retry that would write the same bytes leaves the copy alone: its
    // time is set back an hour, and a rewrite would move it.
    fs::last_write_time(second, fs::last_write_time(second) - std::chrono::hours(1));
    const auto old = fs::last_write_time(second);
    CHECK(!commit(*img, error, diverted));
    CHECK(fs::last_write_time(second) == old);
    CHECK(error.find(second.filename().string()) != std::string::npos);

    // Changed by another program: left alone, the next name takes the copy.
    const std::vector<uint8_t> edited(2000, 0xA5);
    rewriteExternally(second, edited);
    CHECK(!commit(*img, error, diverted));
    CHECK(readFile(second) == edited);
    const fs::path third = p.string() + ".recovered.3.woz";
    CHECK(fs::exists(third));
    CHECK(heldByAMount(third));
    // The copy it abandoned is that program's now: the mount let go of it,
    // so "one image, one drive" no longer refuses to mount it.
    CHECK(!heldByAMount(second));
    if (fs::exists(third)) {
        auto woz = mount(third);
        CHECK(woz->isLoaded() && woz->integrityWarning().empty());
    }

    img.reset();                               // ejected: nothing held any more
    CHECK(!heldByAMount(third));
    CHECK(readFile(p) == original);

    // Mounted again (or in the next run): what a mount wrote is remembered
    // in memory only, so its copy reads as a stranger's — and every remount
    // took a new name, until the 99 ran out. The copy that already holds
    // this very surface is reused, untouched and not held.
    fs::last_write_time(third, fs::last_write_time(third) - std::chrono::hours(1));
    const auto thirdTime = fs::last_write_time(third);
    auto again = mount(p);
    CHECK(breakOneSector(*again, 5) >= 0);
    CHECK(!commit(*again, error, diverted));
    CHECK(error.find(third.filename().string()) != std::string::npos);
    CHECK(fs::last_write_time(third) == thirdTime);
    CHECK(!fs::exists(p.string() + ".recovered.4.woz"));
    CHECK(!heldByAMount(third));
    again.reset();

    // Every name taken by other contents: the refusal says so — it used to
    // say nothing about the copy it did not write.
    const fs::path q = workDir() / "crowded.dsk";
    writeFile(q, original);
    for (int n = 1; n <= 99; ++n)
        writeFile(n == 1 ? q.string() + ".recovered.woz"
                         : q.string() + ".recovered." + std::to_string(n) + ".woz",
                  std::vector<uint8_t>(10, uint8_t(n)));
    auto crowded = mount(q);
    CHECK(breakOneSector(*crowded, 5) >= 0);
    CHECK(!commit(*crowded, error, diverted));
    CHECK(error.find("move them away") != std::string::npos);
    CHECK(!fs::exists(q.string() + ".recovered.100.woz"));
    CHECK(readFile(q) == original);
}

}  // namespace

#if !defined(_WIN32)
/// Two POM2 processes save one image at the same moment: whoever said "saved"
/// has its writes in a file. Both used to find the file unchanged and to
/// replace it, one over the other (2026-12-14).
void twoProcessesSavingAtOnceLoseNothing()
{
    std::printf("-- two processes, one image\n");
    for (int round = 0; round < 4; ++round) {
        const fs::path dir = workDir() / ("race" + std::to_string(round));
        fs::create_directories(dir);
        const fs::path nib = dir / "disk.nib";
        writeFile(nib, std::vector<uint8_t>(std::size_t(DiskImage::kTracks) * DiskImage::kNibblesPerTrack, 0xFF));
        // Both children load the image and say so, then wait for `go` to close.
        int ready[2], go[2];
        const bool piped = ::pipe(ready) == 0 && ::pipe(go) == 0;
        CHECK(piped);
        if (!piped) return;
        pid_t child[2];
        std::fflush(nullptr);
        for (int k = 0; k < 2; ++k) {
            child[k] = ::fork();
            if (child[k] != 0) continue;
            ::close(ready[0]);
            ::close(go[1]);
            auto img = std::make_unique<DiskImage>();
            if (!img->loadFile(nib.string())) ::_exit(9);
            img->setWriteBackEnabled(true);
            img->writeNibbleAt(3 + k, 0, static_cast<uint8_t>(0xA6 + k));
            char byte = 1;
            if (::write(ready[1], &byte, 1) != 1) ::_exit(8);
            ::close(ready[1]);
            (void)!::read(go[0], &byte, 1);   // end of file: both are ready
            ::_exit(img->saveDirty() ? 0 : 1);
        }
        ::close(ready[1]);
        ::close(go[0]);
        char byte = 0;
        for (int k = 0; k < 2; ++k) CHECK(::read(ready[0], &byte, 1) == 1);
        ::close(go[1]);
        ::close(ready[0]);
        // Both have ended before the folder is read: a save still running
        // moves files under the scan.
        for (int k = 0; k < 2; ++k) {
            int status = 0;
            CHECK(child[k] > 0 && ::waitpid(child[k], &status, 0) == child[k]);
            CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
        }
        for (int k = 0; k < 2; ++k) {
            bool kept = false;
            for (const auto& entry : fs::directory_iterator(dir)) {
                const auto bytes = readFile(entry.path());
                const std::size_t where = std::size_t(3 + k) * DiskImage::kNibblesPerTrack;
                kept |= bytes.size() > where && bytes[where] == 0xA6 + k;
            }
            if (!kept) std::printf("round %d: process %d said saved, and its write is in no file\n", round, k);
            CHECK(kept);
        }
    }
}
#endif

int main()
{
#if !defined(_WIN32)
    twoProcessesSavingAtOnceLoseNothing();
#endif
    externalChangeDivertsSectorImage();
    externalChangeKeepingStampDiverts();
    explicitSaveReportsTheDiversion();
    untouchedFileIsWrittenInPlace();
    vanishedSectorImageIsWrittenAgain();
#if !defined(_WIN32)
    fifoAtTheImagePathIsNeverReplaced();
    danglingLinkTargetIsWrittenAgain();
#endif
    touchedButIdenticalFileIsNotAChange();
    twoMountsOfOneImageDoNotDivertEachOther();
    autosaveReportsTheDiversion();
    changedSiblingIsLeftAlone();
    notchedSiblingIsNeverRewritten();
    soundWozMountsWritableAndMatchesItsSource();
    crcMismatchMountsReadOnly();
    unreadableTrackRecordMountsReadOnly();
    trackDataOverTheTrkTableMountsReadOnly();
    overlappingTrackRecordsMountReadOnly();
    partlyDecodableTrackIsRefusedAndRecovered();
    recoveryCopyIsTheMountsOwn();

    std::error_code ec;
    fs::remove_all(workDir(), ec);
    if (failures) {
        std::printf("media_external_change: %d check(s) failed\n", failures);
        return 1;
    }
    std::printf("media_external_change: OK\n");
    return 0;
}
