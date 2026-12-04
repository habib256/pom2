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
    /// A drive whose file another program changed (foreignFile) refuses
    /// every write with the protocol's error answer; reads go on.
    void feed(const uint8_t* bytes, size_t count, std::vector<uint8_t>& replies);
    /// Where a write goes once it is in the memory copy: (drive, block, the
    /// 512 bytes). Returns false to report the write failed to the client.
    using WriteSink = std::function<bool(std::size_t, uint32_t, const uint8_t*)>;
    void setWriteSink(WriteSink sink) { writeSink_ = std::move(sink); }
    /// The durable half of a write: the block into the image FILE, flushed
    /// and synced, following the path if another mount replaced the file
    /// with one of the same size. Refused (false) when the file is no longer
    /// the one `open` read nor the one this process last wrote there — the
    /// repository's rule, "a commit never replaces a file it does not
    /// recognise" (MediaAutosave.h `mediaFileIsOurs`): the drive is then
    /// marked foreign for the rest of the open, and logged once.
    /// For the transport's writer thread (never under the machine's lock).
    bool commitBlock(std::size_t drive, uint32_t block, const uint8_t* data);
    /// Another program changed `drive`'s image file since `open` (set by
    /// commitBlock, on whichever thread commits; read by `feed`'s thread).
    bool foreignFile(std::size_t drive) const
    {
        return drive < foreign_.size() && foreign_[drive].load(std::memory_order_acquire);
    }
    const std::array<std::string, 2>& paths() const { return paths_; }
    const std::array<bool, 2>& readOnly() const { return readOnly_; }

private:
    std::array<std::FILE*, 2> files_{};
    /// The handle for `drive`, re-opened first if the path no longer names
    /// the file it holds — another mount of the same image (an HDV card's
    /// autosave) commits by atomic replace, and every later write here went
    /// to the unlinked old inode and was lost. Only a replacement of the
    /// copy's own size is followed (see the .cpp).
    std::FILE* liveFile(std::size_t drive);
    static void noteOwnBlockWrite(const std::string& path);
    /// The volume's size, from the memory copy: fixed from open to close,
    /// so the CPU thread (respond) and the writer thread (commitBlock) read
    /// it with no lock.
    uint32_t imageBlocks(std::size_t drive) const
    {
        return static_cast<uint32_t>(images_[drive].size() / 512);
    }
    std::array<std::vector<uint8_t>, 2> images_{};   // the memory copies
    WriteSink writeSink_;
    std::array<bool, 2> refusedReplacement_{};       // liveFile's thread only
    /// What `open` read: stat before the read, hash of the bytes read.
    std::array<MediaFileStamp, 2> mounted_{};          // fixed from open to close
    std::array<std::atomic<bool>, 2> foreign_{};
    std::array<bool, 2> writable_{};
    std::array<bool, 2> readOnly_{};
    std::array<std::string, 2> paths_{};
    std::array<uint8_t, 518> packet_{};
    size_t used_ = 0;
    size_t needed_ = 5;

    void respond(std::vector<uint8_t>& replies);
};

} // namespace pom2
