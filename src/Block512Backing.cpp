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

#include "Block512Backing.h"
#include "MediaAutosave.h"
#include "TwoImgHeader.h"
#include "MediaNotch.h"
#include "AtomicFileReplace.h"
#include "Logger.h"
#include "PersistentFs.h"
#include "TwoImg.h"
#include "ProDOSVolume.h"
#include "Utf8Path.h"
#include <cctype>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <utility>

namespace pom2 {

namespace {
constexpr std::uintmax_t kMaxBackingFileBytes = 64u * 1024u * 1024u;
}

// ProDOS block numbers are 16-bit. The highest block INDEX is $FFFF, so a
// volume can hold up to 65536 blocks (indices 0..$FFFF); the synthetic HDV
// card's selectedBlock (uint16_t) reaches every one. The cap is therefore the
// block COUNT 0x10000 — anything that needs index $10000+ is unaddressable.
static_assert(Block512Backing::kMaxBlocks <= 0x10000u,
              "kMaxBlocks must keep the highest block index within 16 bits");

// Phase 1 of the two-phase mount — see the header. Pure file I/O against a
// local buffer: no object state is read or written, so this needs no lock.
bool Block512Backing::readImageFile(const std::string& path, PreparedImage& out,
                                    std::string& error)
{
    if (!readImageBytes(path, out, error)) return false;
    // The claim, here and not in phase 2: its lock is a file opened on the
    // temporary folder (MediaFileLock.h), no business of `stateMutex`.
    out.hold.hold(path);
    return true;
}

bool Block512Backing::readImageBytes(const std::string& path, PreparedImage& out,
                                     std::string& error)
{
    out = PreparedImage{};

    const pom2::MediaFileStamp statBefore = pom2::stampMediaFile(path, /*withHash=*/false);
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    if (!f) {
        error = "Cannot open HDV image: " + path;
        pom2::log().warn("HDV", error);
        return false;
    }

    f.seekg(0, std::ios::end);
    const std::streampos end = f.tellg();
    // The addressable payload is 32 MiB.  Permit a bounded envelope/trailer,
    // but reject sparse/hostile files before allocating their full size.
    if (end < 0 || static_cast<std::uintmax_t>(end) > kMaxBackingFileBytes) {
        error = "HDV image is too large: " + path;
        pom2::log().warn("HDV", error);
        return false;
    }
    const size_t fileSize = static_cast<size_t>(end);
    f.seekg(0, std::ios::beg);
    if (fileSize == 0) {
        error = "HDV image is empty: " + path;
        pom2::log().warn("HDV", error);
        return false;
    }

    out.bytes.resize(fileSize);
    f.read(reinterpret_cast<char*>(out.bytes.data()),
           static_cast<std::streamsize>(out.bytes.size()));
    if (!f) {
        error = "Short read on HDV image: " + path;
        pom2::log().warn("HDV", error);
        out.bytes.clear();
        return false;
    }

    // Host-filesystem write protection, probed HERE rather than at adopt time:
    // it is a syscall, and phase 2 runs under the lock. A chmod-read-only
    // image previously accepted a whole session of writes into RAM and then
    // failed at flush time ("Cannot open … for write", log-only) — silent data
    // loss. Surfacing it as WP makes the guest see the error at write time,
    // like a locked floppy.
    out.hostWritable = !pom2::mediaFileIsReadOnly(path);   // MediaNotch.h

    // The stat taken BEFORE the read (`statBefore`): a writer that slips in
    // during a long read is then seen as a change at the first commit.
    out.stamp = statBefore;
    if (out.stamp.known) out.stamp.hash = pom2::hashMediaBytes(out.bytes.data(), out.bytes.size());
    // Here, in phase 1 and UNLOCKED: it takes the media order's mutex, which a
    // floppy commit holds across its whole write (it was called under
    // stateMutex at the adopt, and a mount then waited for that commit). The
    // same-file re-read in adoptImage still runs this under stateMutex: that
    // rare path waits for a floppy commit in flight.
    pom2::forgetStaleOwnMediaStamp(path, out.stamp);
    out.path  = path;
    out.valid = true;
    error.clear();
    return true;
}

bool Block512Backing::loadImage(const std::string& path)
{
    // Inline form: keep the historical ORDER — flush the outgoing medium
    // first, then read the new one. It matters when both are the same file:
    // reading first would capture the pre-flush bytes and then overwrite the
    // guest's writes with them. adoptImage() detects that collision for the
    // two-phase callers.
    if (refusedWhileDetaching()) return false;
    if (!saveDirty()) return false;

    PreparedImage prepared;
    std::string   error;
    if (!readImageFile(path, prepared, error)) {
        lastError_ = error;
        return false;
    }
    return adoptPrepared(std::move(prepared));
}

// Phase 2 of the two-phase mount — see the header.
bool Block512Backing::refusedWhileDetaching()
{
    if (detachReservation_.expired()) return false;
    lastError_ = "the previous image in this bay is still being saved — "
                 "retry in a moment";
    pom2::log().warn("HDV", lastError_);
    return true;
}

bool Block512Backing::canReloadCleanImage() const
{
    return loaded_ && !detachedSession_ && !synth_ && divertedFrom_.empty() && !isWriteProtected() &&
           isWriteBackEnabled() && sessionCaptureReady() && !anyDirty_;
}

bool Block512Backing::reloadCleanImage(PreparedImage&& prepared)
{
    if (!canReloadCleanImage() || prepared.path != path_ || !prepared.valid) {
        lastError_ = "Wait for disk writes to finish and use an unlocked, file-backed disk";
        return false;
    }
    return adoptPrepared(std::move(prepared));
}

bool Block512Backing::adoptImage(PreparedImage&& prepared)
{
    if (!prepared.valid) {
        lastError_ = "HDV image was not prepared";
        pom2::log().warn("HDV", lastError_);
        return false;
    }
    if (refusedWhileDetaching()) return false;

    // Same file: the prepared bytes were read BEFORE the flush below, so
    // adopting them would silently roll the guest's writes back. Flush, then
    // re-read under the lock. The one path where the two-phase form degrades
    // to the inline cost.
    //
    // This test used to carry an `anyDirty_` term, which was sound only while
    // nothing but the CALLER'S OWN flush could clear the dirty set. Background
    // autosave broke that premise: `collectWriteBack` recomputes `anyDirty_`
    // on a successful commit and `EmulationController::pollBlockWriteBacks`
    // runs it under `stateMutex` on the CPU worker. A commit landing between
    // MediaMount's unlocked whole-file read and its locked adopt therefore
    // left `anyDirty_` FALSE with the file on disk already newer than the
    // bytes in hand — and `adoptPrepared` installed that pre-write image,
    // marked clean, over the mounted volume. RAM behind the file, nothing
    // dirty left to rewrite it, and the next ProDOS allocation cross-links
    // the volume.
    //
    // Re-reading unconditionally on a same-path remount is the fix, rather
    // than a cheaper freshness stamp, because no stamp discriminates here: a
    // block image keeps a FIXED size across commits, and an mtime can tie with
    // the read at one-second filesystem granularity. The extra read costs only
    // the rare remount-the-same-file case, which already paid it when dirty.
    //
    // "Same file" is the FILE, not the spelling: the Disk Library hands out a
    // canonical path, settings keep what the user typed, and a symlink names
    // the image under another name. Comparing strings let `./x.hdv` against
    // `x.hdv` adopt the stale bytes (bug hunt 2026-09-16). `equivalent` is
    // two stats — metadata, not the payload the lock rule is about.
    const bool sameFileNeedsReread =
        loaded_ && !path_.empty() && sameFile(path_, prepared.path);

    // A replacement is an implicit eject. Preserve the current in-memory
    // medium until its opted-in write-back has succeeded; otherwise a failed
    // flush followed by an adopt destroys the only copy of guest writes.
    if (!saveDirty()) return false;

    if (sameFileNeedsReread) {
        PreparedImage reread;
        std::string   error;
        if (!readImageBytes(prepared.path, reread, error)) {
            lastError_ = error;
            return false;
        }
        swap(reread.hold, prepared.hold);   // phase 1's claim, same path
        // Phase 1's buffer is replaced: free it after the lock, not here.
        DeferMediaFileReleases::retireImage(prepared.bytes);
        prepared = std::move(reread);
    }
    return adoptPrepared(std::move(prepared));
}

// The parse-and-adopt half, shared by both entry points. No file I/O: every
// byte it needs is already in `prepared`.
bool Block512Backing::adoptPrepared(PreparedImage&& prepared)
{
    const std::vector<uint8_t>& bytes = prepared.bytes;
    const std::string&          path  = prepared.path;

    // 2IMG / .2mg container: 64-byte header followed by raw block data.
    // Spec: https://apple2.org.za/gswv/a2zine/Docs/DiskImage_2MG_Info.txt
    //   bytes  0..3  magic "2IMG"
    //   bytes 12..15 image format (LE u32) — 0=DOS 3.3 sector, 1=ProDOS, 2=NIB
    //   bytes 16..19 flags         (LE u32) — bit 31 = locked/write-protect
    //                (CiderPress kFlagLocked = 0x80000000), bit 8 =
    //                volume-number-valid, bits 0-7 = volume number
    //   bytes 24..27 data offset   (LE u32) — typically 64
    //   bytes 28..31 data length   (LE u32) — bytes of block data following
    size_t parsedOffset = 0;
    size_t parsedLength = bytes.size();
    bool   parsedWp     = false;
    if (bytes.size() >= 64 &&
        bytes[0] == '2' && bytes[1] == 'I' && bytes[2] == 'M' && bytes[3] == 'G') {
        auto rd32 = [&](size_t o) {
            return static_cast<uint32_t>(bytes[o]) |
                   (static_cast<uint32_t>(bytes[o + 1]) << 8) |
                   (static_cast<uint32_t>(bytes[o + 2]) << 16) |
                   (static_cast<uint32_t>(bytes[o + 3]) << 24);
        };
        const uint32_t format = rd32(12);
        const uint32_t flags  = rd32(16);
        const uint16_t headerLen = static_cast<uint16_t>(bytes[8]) |
                                   (static_cast<uint16_t>(bytes[9]) << 8);
        const uint32_t off    = rd32(24);
        const uint32_t len    = twoImgDataLength(bytes.data());
        if (format != 1) {
            lastError_ = "2IMG image is not in ProDOS block order (format=" +
                         std::to_string(format) + ")";
            pom2::log().warn("HDV", lastError_);
            return false;
        }
        // The data must follow the declared header and every defined field
        // (bytes 0-47). Otherwise bytes the container calls header become
        // guest-visible disk blocks. The floor is 52, not 64: the original
        // magnet.ch 2IMG document says "the length of this header which
        // equals 52 bytes", and some early creators write 52 ([D] CiderPress2
        // DiskArc/Disk/TwoIMG-notes.md @ 3134148d, which quotes it; [B] the
        // GS WorldView 2003 2MG document gives 64 as the "usual size",
        // $30-$3F reserved). A 52-byte header with its data at 52 is legal.
        if (off < 52 || off < headerLen || off > bytes.size() ||
            len == 0 || static_cast<size_t>(off) + len > bytes.size()) {
            lastError_ = "Invalid 2IMG data window (header=" +
                         std::to_string(headerLen) + ", offset=" +
                         std::to_string(off) + ", length=" +
                         std::to_string(len) + ")";
            pom2::log().warn("HDV", lastError_);
            return false;
        }
        parsedOffset = off;
        parsedLength = len;
        // Flags-word semantics live in TwoImg.h (shared with DiskImage
        // and Disk35Image).
        parsedWp     = pom2::twoImgWriteProtected(flags);
    }

    if ((parsedLength % kBlockBytes) != 0) {
        lastError_ = "HDV image data is not a whole number of 512-byte blocks: " +
                     std::to_string(parsedLength);
        pom2::log().warn("HDV", lastError_);
        return false;
    }
    if ((parsedLength / kBlockBytes) > kMaxBlocks) {
        lastError_ = "HDV image has more than 65536 ProDOS blocks: " +
                     std::to_string(parsedLength / kBlockBytes);
        pom2::log().warn("HDV", lastError_);
        return false;
    }

    // The 32 MiB copy this used to make was the whole remaining cost of the
    // locked half. A raw .hdv — no container, payload is the entire file — can
    // simply TAKE the buffer phase 1 already allocated, which turns a memcpy of
    // the medium into a pointer swap. Measured on a 32 MiB image: the locked
    // half went from 10.4 ms to 0.4 ms.
    //
    // A 2IMG still copies: its payload starts 64 bytes in, and moving the
    // buffer then shifting the payload down would be the same memcpy wearing a
    // different hat. Containers are the smaller case and the honest one to pay
    // for.
    if (parsedOffset == 0 && parsedLength == bytes.size()) {
        headerBytes_.clear();
        DeferMediaFileReleases::retireImage(image_);
        image_ = std::move(prepared.bytes);
    } else {
        headerBytes_.assign(bytes.begin(),
                            bytes.begin() + static_cast<std::ptrdiff_t>(parsedOffset));
        // Retire first: `assign` on the live vector freed the outgoing medium
        // under the lock when the payload was larger, and kept a 32 MiB
        // allocation behind a small .2mg when it was smaller.
        DeferMediaFileReleases::retireImage(image_);
        image_.assign(bytes.begin() + static_cast<std::ptrdiff_t>(parsedOffset),
                      bytes.begin() + static_cast<std::ptrdiff_t>(parsedOffset + parsedLength));
    }
    dataOffset_ = parsedOffset;
    dataLength_ = parsedLength;
    wpHeader_   = parsedWp;
    // Host-filesystem write protection: a chmod-read-only image previously
    // accepted a whole session of writes into RAM, then saveDirty() failed
    // at flush time ("Cannot open … for write", log-only) — silent data
    // loss. Probe writability once at load and surface it as WP so the
    // guest sees the error at write time, like a locked floppy.
    hostReadOnly_ = !prepared.hostWritable;
    if (!wpHeader_ && hostReadOnly_) {
        pom2::log().info("HDV",
            "Image file is not writable on disk — mounting "
            "write-protected: " + path);
    }
    detachedSession_ = false;
    supportsWriteBack_ = true;
    synth_      = false;
    folderSync_ = false;
    hostTextConversion_ = false;
    hostFolder_.clear();
    dirtyBlocks_.assign(blockCount(), false);
    blockVersions_.assign(blockCount(), 0);
    ++mountGeneration_;
    mountId_ = pom2::nextMediaCaptureSeq();
    persistenceError_.clear();
    nextWriteBack_ = {};
    anyDirty_ = false;
    path_     = path;
    mountStamp_ = prepared.stamp;
    // Phase 1's claim moves in; the outgoing medium's goes back into
    // `prepared`, released by its owner once the lock is let go. A claim is
    // taken here only for a hand-built `PreparedImage` (MediaAutosave.h).
    mountHold_.adopt(path, &prepared.hold);
    awaitingDivert_ = false;
    diverted_ = false;
    divertedFrom_.clear();
    copyCreated_.reset();
    fileVerdict_ = std::make_shared<std::atomic<int>>(0);
    loaded_   = true;

    pom2::log().info("HDV", "Loaded " + path + " (" +
                            std::to_string(blockCount()) + " blocks)");
    return true;
}

bool Block512Backing::loadFromBytes(std::vector<uint8_t> bytes,
                                    const std::string& label,
                                    const std::string& hostFolder)
{
    if (refusedWhileDetaching()) return false;
    if (!saveDirty()) return false;
    if (bytes.empty() || (bytes.size() % kBlockBytes) != 0) {
        lastError_ = "synthesised image is empty or not a multiple of 512";
        pom2::log().warn("HDV", lastError_);
        return false;
    }
    if (bytes.size() / kBlockBytes > kMaxBlocks) {
        lastError_ = "Synthesised image has more than 65536 ProDOS blocks: " +
                     std::to_string(bytes.size() / kBlockBytes);
        pom2::log().warn("HDV", lastError_);
        return false;
    }
    DeferMediaFileReleases::retireImage(image_);
    image_ = std::move(bytes);
    headerBytes_.clear();
    dataOffset_ = 0;
    dataLength_ = image_.size();
    detachedSession_ = false;
    synth_      = !hostFolder.empty();
    folderSync_ = false;
    hostTextConversion_ = false;
    hostFolder_ = hostFolder;
    // Stamp the snapshot: the write-back decode preserves host files whose
    // mtime is later than this (edited on the host while mounted).
    hasMountTime_ = synth_;
    // From when the build STARTED its scan of this folder, if it recorded one
    // (takeFolderScanStart): an edit made during the scan is then newer.
    mountTime_    = std::filesystem::file_time_type::clock::now();
    if (synth_)
        if (const auto t = pom2::takeFolderScanStart(hostFolder)) mountTime_ = *t;
    preserved_    = synth_ ? std::make_shared<PreservedHostFiles>() : nullptr;
    nameMap_      = synth_ ? pom2::takeFolderNameMap(hostFolder) : nullptr;
    supportsWriteBack_ = synth_;
    wpHeader_   = false;
    hostReadOnly_ = false;
    dirtyBlocks_.assign(blockCount(), false);
    blockVersions_.assign(blockCount(), 0);
    ++mountGeneration_;
    mountId_ = pom2::nextMediaCaptureSeq();
    persistenceError_.clear();
    nextWriteBack_ = {};
    anyDirty_ = false;
    path_     = label;
    mountStamp_ = {};
    mountHold_.release();
    awaitingDivert_ = false;
    diverted_ = false;
    divertedFrom_.clear();
    copyCreated_.reset();
    fileVerdict_ = std::make_shared<std::atomic<int>>(0);
    loaded_   = true;
    pom2::log().info("HDV", "Loaded synthesised volume: " + label +
                            " (" + std::to_string(blockCount()) + " blocks)");
    return true;
}

Block512Backing::~Block512Backing()
{
    DeferMediaFileReleases::retireImage(image_);
}

void Block512Backing::eject()
{
    ++mountGeneration_;
    mountId_ = 0;
    blockVersions_.clear();
    persistenceError_.clear();
    nextWriteBack_ = {};
    DeferMediaFileReleases::retireImage(image_);
    headerBytes_.clear();
    dirtyBlocks_.clear();
    dataOffset_ = 0;
    dataLength_ = 0;
    path_.clear();
    mountStamp_ = {};
    mountHold_.release();
    awaitingDivert_ = false;
    diverted_ = false;
    divertedFrom_.clear();
    copyCreated_.reset();
    fileVerdict_ = std::make_shared<std::atomic<int>>(0);
    hostFolder_.clear();
    detachedSession_ = false;
    loaded_ = false;
    synth_  = false;
    folderSync_ = false;
    hostTextConversion_ = false;
    supportsWriteBack_ = false;
    wpHeader_ = false;
    hostReadOnly_ = false;
    anyDirty_ = false;
    // The Disk Inspector's block map was this medium's (keyed to its mount).
    // An empty backing is not in the window's inventory, so the window can
    // no longer let it go: a map left here was recorded, with the window
    // closed, for the next medium mounted in this bay.
    blockTrail_.reset();
}

bool Block512Backing::saveDirty()
{
    // One call, the whole story: a commit that finds the file replaced or
    // gone only flags it (it holds no whole volume), and the take that
    // follows diverts. This inline form does both at once, so a quit, a card
    // destructor or an SDK host that saves once does not lose the guest's
    // blocks on the refusal (bug hunt 2026-11-25).
    if (saveDirtyOnce()) return true;
    if (synth_ || !loaded_ || fileVerdict_->load() == 0) return false;
    return saveDirtyOnce();
}

bool Block512Backing::saveDirtyOnce()
{
    // Composed from the two-phase pair so there is ONE copy of the write
    // logic. The phases are simply not separated in time here: this entry
    // point is for single-threaded callers (CLI, tests, the flush inside
    // adoptImage), where there is no lock to get out from under.
    PendingWriteBack pending = takeWriteBack();
    if (!pending.valid) return true;

    // takeWriteBack() MOVED the dirty set out; keep the indices so a failed
    // commit can put them back (pre-split behaviour: a failed save leaves
    // the blocks dirty so the next attempt still has them).
    const std::vector<uint32_t> captured = pending.dirtyIndices;
    const bool wasSynth = pending.synth;
    std::string error;
    // min(): "no stamp published" — never a time a walk can produce.
    std::filesystem::file_time_type stamp = std::filesystem::file_time_type::min();
    const bool ok = commitWriteBack(std::move(pending), error, &stamp);
    collectWriteBack();
    if (ok) {
        persistenceError_.clear();
        lastError_.clear();   // a diversion announced by the refused first pass is done
        // The ordered explicit commit supersedes the older background
        // result even if that worker has not published its return value yet.
        backgroundGeneration_ = 0;
        backgroundVersions_.clear();
    }
    // The medium is STILL MOUNTED here (this is the flush path, not the eject
    // path), and the write-back just rewrote host files. Re-stamp the volume
    // so those files are not "host-newer" on the next flush — otherwise the
    // guest's first save landed and every save after it was silently
    // preserved away as if the user had edited the file behind POM2's back.
    //
    // The restamp has to happen when the commit FAILED too (bug hunt #4).
    // `decodeVolumeToFolder` commits files individually. Files written during
    // a partial pass appear newer than the old mount stamp. On the retry
    // `preserveNewerThan` reads those as host edits and skips them —
    // permanently, and it is the guest's own saves that are dropped. The
    // stamp covers everything the failed pass wrote, so adopting it is what
    // keeps the next pass from preserving POM2's own output away.
    //
    // A pass that failed BEFORE its walk (folder gone — an unplugged USB
    // stick — or not creatable / resolvable) wrote nothing and publishes no
    // stamp. Adopting the default `file_time_type{}` there moved the mount
    // stamp to the clock's epoch, after which every host file read as a
    // host edit and every later guest save went to .pom2-conflicts/. A walk
    // that ran (success or partial) always publishes, so this never skips
    // the restamp the paragraph above needs.
    if (wasSynth && synth_ && loaded_ &&
        stamp != std::filesystem::file_time_type::min()) {
        mountTime_    = stamp;
        hasMountTime_ = true;
    }
    if (!ok) {
        lastError_ = error;
        restoreDirty(captured);
        return false;
    }
    return true;
}

Block512Backing::PendingWriteBack
Block512Backing::takeDetachWriteBack(std::vector<uint8_t> scratch)
{
    PendingWriteBack out = takeWriteBack(std::move(scratch));
    if (out.valid) {
        out.reservation    = std::make_shared<const int>(0);
        detachReservation_ = out.reservation;
    }
    return out;
}

Block512Backing::PendingWriteBack
Block512Backing::takeWriteBack(std::vector<uint8_t> scratch)
{
    PendingWriteBack out;
    // `isMediumLocked()`, not `isWriteProtected()`: the notch can be flipped
    // on a MOUNTED image and must not strand blocks the guest already wrote.
    // See the comment on Block512Backing::isMediumLocked.
    if (detachedSession_ || !loaded_ || !anyDirty_ || !keepsWrites()
        || isMediumLocked() || !supportsWriteBack_) {
        return out;                      // valid = false → nothing to commit
    }

    if (writeBackExecutor_) {
        out.commitTicket = std::make_shared<CommitTicket>();
        out.commitTicket->barrier = writeBackExecutor_->reserve(commitTail_);
        commitTail_ = out.commitTicket->barrier;
    }
    // What a commit learnt about the file, off the lock (two atomics, no
    // table and no mutex here). Replaced by another program: from now the
    // mount saves to a copy beside it, as a floppy's does, so the guest's
    // volume is neither merged into a foreign one nor trapped in RAM. The
    // whole volume travels until that copy exists (bug hunt 2026-11-25).
    if (!synth_) {
        const int verdict = fileVerdict_->exchange(0);
        if (verdict != 0) {
            // 1 = the image was replaced: divert, once (a late verdict about
            // the image, from a capture taken before the diversion, keeps the
            // copy). 2 = the COPY was replaced, or its name taken, by another
            // program: leave it, and carry on in a fresh one — the copy used
            // to be merged into whatever was there (bug hunt 2026-12-01).
            if (!diverted_ || verdict == 2) {
                const std::filesystem::path was(pom2::fsPath(diverted_ ? divertedFrom_ : path_));
                std::string ext = pom2::utf8(was.extension());
                for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (ext == ".2mg" || ext == ".2img" || ext.empty()) ext = ".hdv";   // the copy is the bare volume
                const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
                // A second copy of the same mount in the same second must not
                // take the first one's name: a process-unique number.
                const std::string again =
                    diverted_ ? "-" + std::to_string(pom2::nextMediaCaptureSeq()) : std::string();
                if (!diverted_) divertedFrom_ = path_;
                path_ = pom2::utf8(was.parent_path() / pom2::fsPath(pom2::stemWithRoom(pom2::utf8(was.stem())) + ".guest-" + std::to_string(now) + "-" +
                                              std::to_string(mountId_) + again + ext));
                diverted_ = true;
                // A new target, a new verdict: a commit still in flight for
                // the old one (two captures can be, through a sync or an
                // eject during a background save) reports into the old
                // token, which nobody reads. Sharing one, its late verdict
                // re-armed the whole-volume capture over a copy that already
                // existed — so the flag that ends it was never set again, and
                // every later autosave copied up to 32 MiB under the machine
                // lock — or abandoned a fresh, complete copy for another.
                fileVerdict_ = std::make_shared<std::atomic<int>>(0);
                // The copy was never read, so no contents to check. The
                // volume of the image's folder stays: with the image gone,
                // the commit checks the copy's folder against it.
                mountStamp_ = pom2::MediaFileStamp::volumeOnly(mountStamp_);
                awaitingDivert_ = true;
                copyCreated_ = std::make_shared<std::atomic<bool>>(false);
            }
            // Otherwise a verdict about the image from a capture taken before
            // the diversion: the copy stands, and so does its state.
        }
        if (awaitingDivert_ && copyCreated_ && copyCreated_->load()) awaitingDivert_ = false;
    }
    out.captureReservation = pendingWrites_;
    out.valid      = true;
    out.synth      = synth_;
    out.path       = path_;
    out.divertedFrom = divertedFrom_;
    if (awaitingDivert_ && !synth_) out.wholeVolume = image_;
    out.verdict = fileVerdict_;
    out.copyCreated = copyCreated_;
    out.mounted    = mountStamp_;
    out.diverted   = diverted_ && !synth_;
    out.hostFolder = hostFolder_;
    out.dataOffset = diverted_ ? 0 : dataOffset_;   // a copy is the bare volume; the base image keeps its offset
    out.dataLength = dataLength_;

    // Captured in BOTH cases: the file commit writes these blocks, and a
    // failed commit restores them through `restoreDirty` either way.
    // Phase 0 already estimated this count. Avoid growing the index vector
    // repeatedly during a large capture, even if the estimate is stale.
    out.dirtyIndices.reserve(std::min(dirtyBlocks_.size(), scratch.size() / kBlockBytes));
    for (size_t b = 0; b < dirtyBlocks_.size(); ++b) {
        if (!dirtyBlocks_[b]) continue;
        out.dirtyIndices.push_back(static_cast<uint32_t>(b));
    }

    if (synth_) {
        // The folder decode needs the whole volume, so it is copied. That is
        // a memcpy of at most the image size — microseconds against the
        // directory walk and the file writes phase 2 does.
        out.synthImage   = image_;
        out.hasMountTime = hasMountTime_;
        out.mountTime    = mountTime_;
        out.textConversion = hostTextConversion_;
        out.preserved    = preserved_;
        out.nameMap      = nameMap_;
    } else {
        // The file case only needs the blocks that actually changed, which
        // is normally a handful even on a 32 MiB image. When it is NOT a
        // handful — a volume copy or a format dirties most of the 65536 —
        // the cost here is not the memcpy but the FRESH allocation it used
        // to land in: 30 MiB of pages first touched with `stateMutex` held,
        // 3-5 ms on a desktop and 33 ms on a CI virtual machine
        // (storage_lock_budget D, 2026-11-01). A caller with an unlocked
        // phase 0 hands in a buffer it already sized and touched
        // (`pom2::prefaultCaptureBuffer`, MediaMount.h): used as is when it
        // is large enough — a shrink frees nothing and faults nothing. Too
        // small (the guest dirtied more blocks since phase 0), or absent,
        // it grows here, which is the old cost for the rare case.
        out.dirtyBytes = std::move(scratch);
        const size_t needed = out.dirtyIndices.size() * kBlockBytes;
        if (out.dirtyBytes.size() != needed) out.dirtyBytes.resize(needed);
        // Contiguous runs copy in one memcpy each: a whole-volume dirty
        // set is one call, not 60000.
        size_t i = 0, off = 0;
        while (i < out.dirtyIndices.size()) {
            size_t j = i + 1;
            while (j < out.dirtyIndices.size() &&
                   out.dirtyIndices[j] == out.dirtyIndices[j - 1] + 1)
                ++j;
            const size_t bytes = (j - i) * kBlockBytes;
            std::memcpy(out.dirtyBytes.data() + off,
                        image_.data() +
                            static_cast<size_t>(out.dirtyIndices[i]) * kBlockBytes,
                        bytes);
            off += bytes;
            i = j;
        }
    }

    // The move half of "move out": retire what was captured, atomically
    // under the caller's lock. A guest write landing while phase 2 runs
    // unlocked re-marks its block; it is NOT in this payload, so its flag
    // must survive for the eject's own inline flush (or the next save).
    std::fill(dirtyBlocks_.begin(), dirtyBlocks_.end(), false);
    anyDirty_ = false;
    return out;
}

uint32_t Block512Backing::dirtyBlockCount() const
{
    if (!anyDirty_) return 0;
    return static_cast<uint32_t>(
        std::count(dirtyBlocks_.begin(), dirtyBlocks_.end(), true));
}

void Block512Backing::restoreDirty(const std::vector<uint32_t>& indices)
{
    for (uint32_t b : indices) {
        if (b < dirtyBlocks_.size()) {
            dirtyBlocks_[b] = true;
            anyDirty_ = true;
        }
    }
}

void Block512Backing::adoptFolderStamp(const std::string& folder,
                                       std::filesystem::file_time_type stamp)
{
    if (!synth_ || !loaded_ || folder.empty() ||
        stamp == std::filesystem::file_time_type::min() ||
        !sameFile(hostFolder_, folder))
        return;
    mountTime_    = stamp;
    hasMountTime_ = true;
}

bool Block512Backing::commitWriteBack(PendingWriteBack&& pending,
                                      std::string& error,
                                      std::filesystem::file_time_type* newMountTime,
                                      std::string* notice)
{
    if (!pending.valid) return true;
    // No machine state is accessed here. Serialize full read/modify/rename
    // transactions in capture order, including the final eject/quit flush.
    struct Complete {
        std::shared_ptr<CommitBarrier> barrier;
        ~Complete() { if (barrier) barrier->complete(); }
    } complete{pending.commitTicket ? pending.commitTicket->barrier : nullptr};
    if (complete.barrier) complete.barrier->wait();

    // Two mounted backings can name the same file or the same host folder
    // (even via different paths). Serialize complete host transactions, not
    // just rename: otherwise two workers can each read the old file and lose
    // the other's disjoint blocks, or collide on the sibling temporary. The
    // synth branch takes it too (MED-1): two decodes of one tree interleaved
    // their file writes with the losing blocks already retired clean. The
    // mount refuses a second bay on one folder; this is the backstop for a
    // pair that got past it (a restore, a race with the check). This mutex
    // is never used by guest reads/writes or capture; only off-machine I/O.
    // Taken after the per-mount barrier, which never waits on it.
    static std::mutex imageCommitMutex;
    std::lock_guard<std::mutex> commitLock(imageCommitMutex);

    if (pending.synth) {
        std::unique_lock<std::mutex> stickyLock;
        std::set<std::string>* sticky = nullptr;
        if (pending.preserved) {
            stickyLock = std::unique_lock<std::mutex>(pending.preserved->mutex);
            sticky = &pending.preserved->paths;
        }
        pom2::ProDOSDecodeResult r = pom2::decodeVolumeToFolder(
            pending.synthImage, pending.hostFolder,
            pending.hasMountTime ? &pending.mountTime : nullptr, sticky,
            pending.textConversion, pending.nameMap.get());
        // Published BEFORE the failure return: a failed pass has usually
        // still written part of the tree, and those files carry the decode's
        // stamp. Returning early left the caller with nothing to adopt.
        // Not when the decode stopped before its walk (completedAt still
        // default): nothing was written, so the old stamp stays valid.
        if (newMountTime && r.completedAtValid) *newMountTime = r.completedAt;
        if (!r.ok) {
            error = r.error;
            pom2::log().warn("HDV", "Synth folder write-back failed: " + error);
            return false;
        }
        if (notice && r.filesConflicted != 0)
            *notice = std::to_string(r.filesConflicted) +
                " conflict(s): guest copies in .pom2-conflicts/";
        pom2::log().info("HDV", "Synth folder write-back: " +
                                std::to_string(r.filesWritten) + " file(s) → " +
                                pending.hostFolder);
        // Browser build: the host "folder" lives in the IDBFS mount, and a
        // write there reaches IndexedDB only when something flushes. No-op
        // natively — the decode's rename+fsync is already durable.
        markPersistentStateDirty();
        return true;
    }

    // Another POM2's save of this image waits, or this one for it: the check,
    // the read, the rename and the stamp are one step for both.
    const pom2::MediaCommitLock turn(pom2::mediaPathKey(pending.path));

    // A file another program replaced since the mount (a sync tool, a disk
    // editor) is never patched: the guest's blocks merged into a foreign
    // ProDOS volume cross-link it (bug hunt 2026-11-25; floppies divert to a
    // sibling in commitMediaInOrder). The blocks stay dirty in the machine,
    // as after any failed commit, and the message says why.
    if (!pom2::mediaFileIsOurs(pending.path, pending.mounted)) {
        if (pending.verdict) pending.verdict->store(1);
        error = pending.path + " was changed by another program since it was mounted; "
                "POM2 did not write into it: your disk goes to a copy beside it "
                "(.guest-…) at the next save (repeat the command).";
        pom2::log().warn("HDV", error);
        return false;
    }
    // A diverted mount's copy has no mount-time stamp (the mount never read
    // it), so the check above waves it through; the copy is a file all the
    // same, and another program can rewrite it. Only what a commit of this
    // process last left there is patched (or a copy that is gone, created
    // again below or reported missing).
    if (pending.diverted && !pom2::mediaFileIsOurOwnWrite(pending.path)) {
        if (pending.verdict) pending.verdict->store(2);
        error = pending.path + " was changed by another program; POM2 did not "
                "write into it: your disk goes to a new copy beside it at the "
                "next save (repeat the command).";
        pom2::log().warn("HDV", error);
        return false;
    }
    // A diverted mount whose copy is not there yet: the whole volume makes it.
    if (!pending.wholeVolume.empty()) {
        std::error_code probe;
        if (!std::filesystem::exists(std::filesystem::symlink_status(pom2::fsPath(pending.path), probe))) {
            // Not into an empty mount point: the volume the image was on
            // dropped, and the folder is now the root file system's (bug
            // hunt 2026-12-22). Retried until the volume is back. The image
            // still there under its name is proof enough (2026-12-23).
            if (!pom2::mediaCopyFolderUsable(pending.path, pending.divertedFrom, pending.mounted)) {
                error = pom2::mediaVolumeGoneError(pending.path);
                pom2::log().warn("HDV", error);
                return false;
            }
            const std::filesystem::path tmp = tempSiblingPath(pom2::fsPath(pending.path));
            std::error_code ec;
            bool ok = prepareTempPath(tmp, ec);
            if (ok) {
                std::ofstream sink(tmp, std::ios::binary | std::ios::trunc);
                sink.write(reinterpret_cast<const char*>(pending.wholeVolume.data()),
                           static_cast<std::streamsize>(pending.wholeVolume.size()));
                sink.close();
                ok = static_cast<bool>(sink) && publishNewFileAtomic(tmp, pom2::fsPath(pending.path), ec);
            }
            if (!ok) {
                error = "Cannot create the copy " + pending.path + (ec ? ": " + ec.message() : "");
                std::error_code ignored;
                std::filesystem::remove(tmp, ignored);
                // The name was taken meanwhile (the publish refuses to
                // replace): retrying it would fail for ever — the next
                // capture takes a fresh one.
                std::error_code taken;
                if (pending.verdict && std::filesystem::exists(
                        std::filesystem::symlink_status(pom2::fsPath(pending.path), taken)))
                    pending.verdict->store(2);
                pom2::log().warn("HDV", error);
                return false;
            }
            if (pending.copyCreated) pending.copyCreated->store(true);
            // Only now that it exists may a settings key name the copy: a
            // key naming a file not there yet would relaunch on nothing.
            pom2::mediaDiversionEpoch().fetch_add(1, std::memory_order_release);
            pom2::noteOwnMediaWrite(pending.path, pending.wholeVolume.data(), pending.wholeVolume.size());
            markPersistentStateDirty();
            if (notice) *notice = "saved to a copy: " + pending.path;
            pom2::log().info("HDV", "Saved the whole volume to the copy " + pending.path);
            return true;
        }
    }
    // Rewrite a complete sibling copy, preserving the 2IMG envelope and any
    // trailer.  An in-place series of 512-byte writes could leave the user's
    // only image half-updated when a later write/flush failed.
    std::ifstream source(pom2::fsPath(pending.path), std::ios::binary | std::ios::ate);
    if (!source) {
        // A diverted mount's copy deleted from a folder that is still there
        // (it looks like junk beside the image) never comes back, and only
        // the dirty blocks travel: no retry could rebuild it, every later
        // save failed, and the quit lost the guest's writes. The next take
        // starts a fresh copy and sends the whole volume.
        std::error_code gone;
        const auto copyPath = pom2::fsPath(pending.path);
        const auto folder = copyPath.has_parent_path() ? copyPath.parent_path()
                                                       : std::filesystem::path(".");
        const bool missing = !std::filesystem::exists(std::filesystem::symlink_status(copyPath, gone));
        // A folder still there but no longer on the image's volume is an
        // empty mount point: no new copy into it (the root file system's),
        // and the rescue at quit goes elsewhere (bug hunt 2026-12-22).
        if (missing && !(pending.diverted
                ? pom2::mediaCopyFolderUsable(pending.path, pending.divertedFrom, pending.mounted)
                : pom2::mediaFolderOnItsVolume(pending.path, pending.mounted))) {
            error = pom2::mediaVolumeGoneError(pending.path);
            pom2::log().warn("HDV", error);
            return false;
        }
        if (pending.diverted && pending.verdict && pending.wholeVolume.empty() && missing &&
            std::filesystem::is_directory(folder, gone)) {
            pending.verdict->store(2);
            error = pending.path + " was removed; your disk goes, whole, to a new copy "
                    "beside it at the next save (repeat the command).";
            pom2::log().warn("HDV", error);
            return false;
        }
        // A file that is gone is not replaced: an unplugged stick comes back,
        // and the save lands when it does (pinned by block_autosave).
        error = "Cannot open " + pending.path + " for read";
        pom2::log().warn("HDV", error);
        return false;
    }
    const std::streampos end = source.tellg();
    if (end < 0 ||
        static_cast<size_t>(end) < pending.dataOffset + pending.dataLength ||
        static_cast<std::uintmax_t>(end) > kMaxBackingFileBytes) {
        error = "Source image changed size before save: " + pending.path;
        pom2::log().warn("HDV", error);
        return false;
    }
    source.seekg(0, std::ios::beg);
    std::vector<uint8_t> output(static_cast<size_t>(end));
    if (!source.read(reinterpret_cast<char*>(output.data()),
                     static_cast<std::streamsize>(output.size()))) {
        error = "Short read on " + pending.path;
        pom2::log().warn("HDV", error);
        return false;
    }
    // Closed before the rename below: Windows replaces no file that a stream
    // still has open, so no hard disk could be saved there (2026-12-24).
    source.close();
    for (size_t i = 0; i < pending.dirtyIndices.size(); ++i) {
        std::memcpy(output.data() + pending.dataOffset +
                        static_cast<size_t>(pending.dirtyIndices[i]) * kBlockBytes,
                    pending.dirtyBytes.data() + i * kBlockBytes,
                    kBlockBytes);
    }
    const size_t written = pending.dirtyIndices.size();

    // Unique per process + per call: a fixed `<image>.pom2tmp` is the name
    // every POM2 instance derives, so two of them flushing the same image
    // truncated each other's in-flight write. See tempSiblingPath().
    const std::filesystem::path tmp = tempSiblingPath(pom2::fsPath(pending.path));
    // Same temp-path scrutiny as `Disk35Image::saveDirty` and every other
    // AtomicFileReplace caller: the TARGET was validated at mount, but this
    // sibling name is derived afterwards and gets none of that. A symlink
    // planted at <image>.pom2tmp redirects the trunc onto whatever it points
    // at and the rename then carries the link away, destroying the user's
    // image with nothing left to show what happened; a hard link to the image
    // itself truncates it before anything is committed. See prepareTempPath.
    std::error_code prepEc;
    if (!prepareTempPath(tmp, prepEc)) {
        error = "Temp path unusable " + pom2::utf8(tmp) + ": " + prepEc.message();
        pom2::log().warn("HDV", error);
        return false;
    }
    std::ofstream sink(tmp, std::ios::binary | std::ios::trunc);
    if (!sink ||
        !sink.write(reinterpret_cast<const char*>(output.data()),
                    static_cast<std::streamsize>(output.size()))) {
        error = "Write failed on " + pom2::utf8(tmp);
        sink.close();
        std::error_code ignored;
        std::filesystem::remove(tmp, ignored);
        pom2::log().warn("HDV", error);
        return false;
    }
    sink.flush();
    sink.close();
    if (!sink) {
        error = "Flush failed on " + pom2::utf8(tmp);
        std::error_code ignored;
        std::filesystem::remove(tmp, ignored);
        pom2::log().warn("HDV", error);
        return false;
    }
    // Carries the image's mode across the inode swap, read at the rename
    // under the notch's lock (MediaNotch.h) — not before the write.
    std::error_code ec;
    if (!replaceMediaFileAtomic(tmp, pom2::fsPath(pending.path), ec)) {
        error = "Cannot replace " + pending.path + ": " + ec.message();
        std::error_code ignored;
        std::filesystem::remove(tmp, ignored);
        pom2::log().warn("HDV", error);
        return false;
    }
    // Browser build: images under /persistent reach IndexedDB on the next
    // IDBFS flush. Uploaded /uploads images remain in MEMFS; preserving
    // those requires a session or Automatic resume. No-op natively.
    markPersistentStateDirty();
    // Written there: the folder is good again for a rescue, whatever an
    // earlier refused save found.
    pom2::noteMediaFolderOffVolume(pom2::mediaFolderOf(pending.path), false);
    pom2::noteOwnMediaWrite(pending.path, output.data(), output.size());   // ours: the next commit recognises it
    pom2::log().info("HDV", "Saved " + std::to_string(written) +
                            " modified block(s) to " + pending.path);
    return true;
}

void Block512Backing::markDirty(uint32_t blk)
{
    if (blk < changed_.size() && tracksChanges()) changed_[blk] = 1;
    if (blk < blockVersions_.size()) ++blockVersions_[blk];
    if (blk < dirtyBlocks_.size() && !dirtyBlocks_[blk]) {
        dirtyBlocks_[blk] = true;
        anyDirty_ = true;
    }
}

bool Block512Backing::readBlock(uint32_t blk, uint8_t* dst512) const
{
    // Check block numbers before forming byte offsets: size_t is 32-bit in
    // WASM, where block $800000 * 512 wraps to the start of the image.
    if (blk >= blockCount()) return false;
    const size_t base = static_cast<size_t>(blk) * kBlockBytes;
    bumpActivity();
    if (activityClock_) noteBlockAccess(blk, false);   // the Disk Inspector (HeadTrail.h)
    std::memcpy(dst512, &image_[base], kBlockBytes);
    return true;
}

bool Block512Backing::writeBlock(uint32_t blk, const uint8_t* src512)
{
    if (isWriteProtected()) return false;
    if (blk >= blockCount()) return false;   // before 32-bit offset multiplication
    const size_t base = static_cast<size_t>(blk) * kBlockBytes;
    bumpActivity();
    if (activityClock_) noteBlockAccess(blk, true);
    if (std::memcmp(&image_[base], src512, kBlockBytes) != 0) {
        if (replayWithholdsMediaWrite()) return true;   // a diverging replay (header)
        std::memcpy(&image_[base], src512, kBlockBytes);
        markDirty(blk);
        // A rewind may not cross a media write — see mediaWriteEpoch() in
        // the header. Bumped here rather than in markDirty(): that one is
        // idempotent per block (and is also how a failed commit re-marks
        // its captured set), so a second write to the same block, or a
        // restoreDirtyBlocks, would not move the epoch.
        noteMediaWrite();
    }
    return true;
}

uint8_t Block512Backing::readByte(size_t absolute) const
{
    if (!loaded_) return 0xFF;
    bumpActivity();
    if (activityClock_) noteBlockAccess(static_cast<uint32_t>(absolute / kBlockBytes), false);
    return (absolute < image_.size()) ? image_[absolute] : 0xFF;
}

void Block512Backing::writeByteLatched(size_t absolute, uint8_t v)
{
    if (!loaded_ || wpHeader_) return;
    bumpActivity();
    if (activityClock_) noteBlockAccess(static_cast<uint32_t>(absolute / kBlockBytes), true);
    if (absolute < image_.size() && image_[absolute] != v) {
        if (replayWithholdsMediaWrite()) return;        // see writeBlock
        image_[absolute] = v;
        markDirty(static_cast<uint32_t>(absolute / kBlockBytes));
        noteMediaWrite();                       // see writeBlock
    }
}

void Block512Backing::writeByte(size_t absolute, uint8_t v)
{
    if (!loaded_ || isWriteProtected()) return;
    bumpActivity();
    if (activityClock_) noteBlockAccess(static_cast<uint32_t>(absolute / kBlockBytes), true);
    if (absolute < image_.size() && image_[absolute] != v) {
        if (replayWithholdsMediaWrite()) return;        // see writeBlock
        image_[absolute] = v;
        markDirty(static_cast<uint32_t>(absolute / kBlockBytes));
        noteMediaWrite();                       // see writeBlock
    }
}

} // namespace pom2
