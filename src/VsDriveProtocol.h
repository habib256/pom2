// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#pragma once

#include "MediaAutosave.h"   // MediaFileStamp: is the image file still ours?

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace pom2 {

// ADTPro VSDrive wire protocol: two 512-byte ProDOS block volumes over an
// eight-bit serial stream. The parser accepts arbitrary packet boundaries.
class VsDriveProtocol {
public:
    VsDriveProtocol() = default;
    ~VsDriveProtocol();
    VsDriveProtocol(const VsDriveProtocol&) = delete;
    VsDriveProtocol& operator=(const VsDriveProtocol&) = delete;

    bool open(const std::array<std::string, 2>& paths, std::string& error);
    bool open(const std::array<std::string, 2>& paths,
              const std::array<bool, 2>& readOnly, std::string& error);
    void close();
    void resetPacket();
    /// A request has begun and is not complete yet (AdtServer's stale rule).
    bool midPacket() const { return used_ != 0; }
    /// Bytes from the client, answers appended to `replies`. Pure memory
    /// once a write sink is set: the images are read whole at `open`, every
    /// read is served from that copy, and a write lands in it and goes to the
    /// sink — so the transport can answer on the CPU thread, in the machine's
    /// time (VsDriveTransport.cpp), with no file I/O under the machine's
    /// lock. Without a sink a write is committed to the file before the
    /// answer (fsync included), and reaches the memory copy only once it is.
    /// A drive whose file another program changed (foreignFile) goes on
    /// taking writes: they go to the copy beside it (divertedTo).
    void feed(const uint8_t* bytes, size_t count, std::vector<uint8_t>& replies);
    /// Where a write goes once it is in the memory copy: (drive, block, the
    /// 512 bytes). Returns false to report the write failed to the client.
    using WriteSink = std::function<bool(std::size_t, uint32_t, const uint8_t*)>;
    void setWriteSink(WriteSink sink) { writeSink_ = std::move(sink); }
    /// The durable half of a write: the block into the image FILE, flushed
    /// and synced, following the path if another mount replaced the file
    /// with one of the same size. The repository's rule, "a commit never
    /// replaces a file it does not recognise" (MediaAutosave.h
    /// `mediaFileIsOurs`): when the file is no longer the one `open` read
    /// nor the one this process last wrote there — or is gone — the drive
    /// is DIVERTED, as a floppy's or a hard disk's mount is: the guest's
    /// whole volume as the memory copy holds it (every write already
    /// answered "written", queued or not) goes to a new file beside the
    /// image, `<name>.guest-<timestamp><ext>` (or, when that folder cannot
    /// take it, the host's rescue folder, MediaRescue.h), never over an
    /// existing file; this block and every later one go to that copy for the
    /// rest of the open, and the image is never written again. False when
    /// the copy could not be written either (logged at ERROR, once per
    /// failing streak): the caller retries, and the guest's writes are still
    /// whole in memory. For the transport's writer thread, or `feed`'s
    /// thread without a sink — one thread per open (never under the
    /// machine's lock).
    bool commitBlock(std::size_t drive, uint32_t block, const uint8_t* data);
    /// Another program changed (or removed) `drive`'s image file since
    /// `open` (set by commitBlock, on whichever thread commits). The drive's
    /// writes go to `divertedTo(drive)` once that copy exists.
    bool foreignFile(std::size_t drive) const
    {
        return drive < foreign_.size() && foreign_[drive].load(std::memory_order_acquire);
    }
    /// The copy a diverted drive writes to; empty until it exists. Any thread.
    std::string divertedTo(std::size_t drive) const;
    /// The file `drive` serves and writes: the copy once diverted, else the
    /// opened image — what the settings remember, so the next launch serves
    /// the guest's volume, as an HDV's diverted key does. Any thread.
    std::string servedPath(std::size_t drive) const;
    /// The paths as opened (fixed from open to close).
    const std::array<std::string, 2>& paths() const { return paths_; }
    const std::array<bool, 2>& readOnly() const { return readOnly_; }
    /// The last copy (MediaRescue.h `rescueMediumBytes`), for a commit that
    /// can no longer be retried — the transport stopping with writes still
    /// failing: the memory copy of `drive` goes whole beside its file or to
    /// the host's rescue folder, and the outcome is logged at ERROR. Only
    /// once nothing feeds the protocol any more. True when the copy landed.
    bool rescueUnsaved(std::size_t drive, const std::string& why);

private:
    std::array<std::FILE*, 2> files_{};
    /// The handle for `drive`, re-opened first if the path no longer names
    /// the file it holds — another mount of the same image (an HDV card's
    /// autosave) commits by atomic replace, and every later write here went
    /// to the unlinked old inode and was lost. Only a replacement of the
    /// copy's own size is followed (see the .cpp).
    std::FILE* liveFile(std::size_t drive);
    /// Divert `drive` (commitBlock): the whole memory copy to a new file,
    /// then that file opened for the writes to come. Commit thread.
    bool divert(std::size_t drive, const std::string& why);
    /// The memory copy of `drive`, whole, as it stands (imageMtx_).
    std::vector<uint8_t> snapshot(std::size_t drive);
    static void noteOwnBlockWrite(const std::string& path);
    /// The volume's size, from the memory copy: fixed from open to close,
    /// so the CPU thread (respond) and the writer thread (commitBlock) read
    /// it with no lock.
    uint32_t imageBlocks(std::size_t drive) const
    {
        return static_cast<uint32_t>(images_[drive].size() / 512);
    }
    std::array<std::vector<uint8_t>, 2> images_{};   // the memory copies
    /// Held by `respond` while it lays a written block into a memory copy
    /// (the CPU thread) and by `snapshot` while it copies one whole (the
    /// commit thread): a diversion never saves half a block. Memory only —
    /// no file I/O is ever done under it.
    std::mutex imageMtx_;
    WriteSink writeSink_;
    std::array<bool, 2> refusedReplacement_{};       // liveFile's thread only
    /// What `open` read: stat before the read, hash of the bytes read.
    std::array<MediaFileStamp, 2> mounted_{};          // fixed from open to close
    std::array<std::atomic<bool>, 2> foreign_{};
    /// Where the commit thread writes `drive`: the image, or its copy once
    /// diverted. Written by that thread only, under divertMtx_ (other
    /// threads read it through servedPath / divertedTo).
    std::array<std::string, 2> target_{};
    std::array<bool, 2> diverted_{};                   // divertMtx_
    mutable std::mutex divertMtx_;
    std::array<bool, 2> divertFailing_{};              // commit thread only
    /// Lives as long as the open: the copies it writes are held by it
    /// (MediaAutosave.h `holdMediaSideFile`), so no drive mounts one while
    /// this server still saves into it.
    std::shared_ptr<const void> holdToken_;
    std::array<bool, 2> writable_{};
    std::array<bool, 2> readOnly_{};
    std::array<std::string, 2> paths_{};
    std::array<uint8_t, 518> packet_{};
    size_t used_ = 0;
    size_t needed_ = 5;

    void respond(std::vector<uint8_t>& replies);
};

} // namespace pom2
