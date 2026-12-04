// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "VsDriveProtocol.h"

#include "Block512Backing.h"   // pom2::noteMediaWrite
#include "HostClock.h"
#include "Logger.h"
#include "Utf8Path.h"

#include <sys/stat.h>
#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <ctime>
#include <mutex>
#include <string>
#include <utility>

namespace pom2 {
namespace {

uint8_t checksum(const uint8_t* data, size_t count)
{
    uint8_t sum = 0;
    for (size_t i = 0; i < count; ++i) sum ^= data[i];
    return sum;
}

std::array<uint8_t, 4> prodosDateTime()
{
    const std::tm local = hostLocalTimeNow();   // HostClock.h: or a recording's own clock
    const uint16_t clock = static_cast<uint16_t>(local.tm_min | local.tm_hour << 8);
    const uint16_t date = static_cast<uint16_t>(local.tm_mday |
        (local.tm_mon + 1) << 5 | ((local.tm_year + 1900) % 100) << 9);
    return {static_cast<uint8_t>(clock), static_cast<uint8_t>(clock >> 8),
            static_cast<uint8_t>(date), static_cast<uint8_t>(date >> 8)};
}

} // namespace

VsDriveProtocol::~VsDriveProtocol() { close(); }

bool VsDriveProtocol::open(const std::array<std::string, 2>& paths,
                           std::string& error)
{
    return open(paths, {}, error);
}

bool VsDriveProtocol::open(const std::array<std::string, 2>& paths,
                           const std::array<bool, 2>& readOnly,
                           std::string& error)
{
    close();
    if (paths[0].empty() && paths[1].empty()) {
        error = "Select at least one ProDOS image.";
        return false;
    }
    for (size_t i = 0; i < paths.size(); ++i) {
        if (paths[i].empty()) continue;
        std::FILE* file = readOnly[i] ? nullptr : pom2::fopenUtf8(paths[i], "r+b");
        const bool writable = file != nullptr;
        if (!file) file = pom2::fopenUtf8(paths[i], "rb");
        if (!file) {
            error = "Cannot open VSDrive " + std::to_string(i + 1) + ": " + paths[i];
            close();
            return false;
        }
        if (std::fseek(file, 0, SEEK_END) != 0) {
            std::fclose(file);
            error = "Cannot measure VSDrive image: " + paths[i];
            close();
            return false;
        }
        const long length = std::ftell(file);
        if (length < 512 || length % 512 != 0 || length > 65536L * 512L) {
            std::fclose(file);
            error = "VSDrive image must contain 1–65536 ProDOS blocks: " + paths[i];
            close();
            return false;
        }
        // The whole image in memory (at most 32 MiB): the client's reads
        // are then served on the CPU thread with no file I/O (feed). Stat
        // FIRST, then read: a writer slipping in between is then seen as a
        // change at the first commit instead of being missed.
        MediaFileStamp stamp = stampMediaFile(paths[i], /*withHash=*/false);
        std::vector<uint8_t> image(static_cast<std::size_t>(length));
        if (std::fseek(file, 0, SEEK_SET) != 0 ||
            std::fread(image.data(), 1, image.size(), file) != image.size()) {
            std::fclose(file);
            error = "Cannot read VSDrive image: " + paths[i];
            close();
            return false;
        }
        if (stamp.known) stamp.hash = hashMediaBytes(image.data(), image.size());
        // A record of an earlier write of ours that no longer describes the
        // file must not answer for this open (Block512Backing does the same).
        forgetStaleOwnMediaStamp(paths[i], stamp);
        mounted_[i] = stamp;
        images_[i] = std::move(image);
        files_[i] = file;
        writable_[i] = writable;
        readOnly_[i] = !writable;
        paths_[i] = paths[i];
    }
    error.clear();
    resetPacket();
    return true;
}

std::FILE* VsDriveProtocol::liveFile(std::size_t drive)
{
    std::FILE* f = files_[drive];
#if !defined(_WIN32)
    if (!f || paths_[drive].empty()) return f;
    struct stat open{}, named{};
    if (::fstat(fileno(f), &open) != 0 || ::stat(paths_[drive].c_str(), &named) != 0)
        return f;
    if (open.st_dev == named.st_dev && open.st_ino == named.st_ino) return f;
    std::FILE* fresh = pom2::fopenUtf8(paths_[drive], writable_[drive] ? "r+b" : "rb");
    if (!fresh) return f;
    // Followed only when it is the same size as the copy being served. The
    // range the guest sees is the copy's (respond, imageBlocks), and until
    // 2026-12-04 this re-read the size into the counter respond tested — a
    // larger replacement let a guest read and write past the copy's end, and
    // that counter was written here, on the writer thread, while the CPU
    // thread read it. A file of another size is another volume: the old
    // handle is kept, and its blocks keep going to the inode it names.
    if (std::fseek(fresh, 0, SEEK_END) == 0 &&
        std::ftell(fresh) == static_cast<long>(images_[drive].size())) {
        std::fclose(f);
        files_[drive] = fresh;
        refusedReplacement_[drive] = false;
        return fresh;
    }
    std::fclose(fresh);
    if (!refusedReplacement_[drive]) {
        refusedReplacement_[drive] = true;
        log().warn("VSDrive", "drive " + std::to_string(drive + 1) + ": " + paths_[drive] +
                              " was replaced by a file of another size; writes stay on the "
                              "image that was opened (said once)");
    }
#endif
    return f;
}

void VsDriveProtocol::close()
{
    for (auto& file : files_) {
        if (file) std::fclose(file);
        file = nullptr;
    }
    for (auto& image : images_) image.clear();
    refusedReplacement_.fill(false);
    mounted_.fill(MediaFileStamp{});
    for (auto& f : foreign_) f.store(false, std::memory_order_release);
    writable_.fill(false);
    readOnly_.fill(false);
    paths_ = {};
    resetPacket();
}

void VsDriveProtocol::resetPacket()
{
    used_ = 0;
    needed_ = 5;
}

void VsDriveProtocol::feed(const uint8_t* bytes, size_t count,
                            std::vector<uint8_t>& replies)
{
    for (size_t i = 0; i < count; ++i) {
        const uint8_t byte = bytes[i];
        if (used_ == 0 && byte != 0xC5) continue;
        packet_[used_++] = byte;
        if (used_ == 5) {
            const uint8_t cmd = packet_[1];
            // $01 is ADTPro's original read (drive 1, no timestamp); $02-$05
            // are write/read for drives 1 and 2 (CommsThread.java). $01 was
            // refused, so a client that used it hung waiting for a reply.
            if (checksum(packet_.data(), 4) != packet_[4] || cmd < 1 || cmd > 5) {
                resetPacket();
                continue;
            }
            needed_ = (cmd & 1) ? 5 : 518;
        }
        if (used_ == needed_) {
            respond(replies);
            resetPacket();
        }
    }
}

bool VsDriveProtocol::commitBlock(std::size_t drive, uint32_t block, const uint8_t* data)
{
    if (drive >= files_.size() || foreignFile(drive)) return false;
    // Recognised, or not written at all (CLAUDE.md, "A commit never replaces
    // a file it does not recognise"; bug hunt 2026-12-04): the file must still
    // be what `open` read, or what a commit of THIS process last left there —
    // this protocol's own writes (noteOwnBlockWrite below) and any other
    // mount's, such as an HDV card's autosave of the same image, which
    // commits by atomic replace and records itself in the shared `own`
    // stamp. A file another program wrote is left byte-identical: the drive
    // refuses writes from here on, reads go on from the memory copy, and the
    // user is told once. Nothing is diverted to a sibling: the guest's
    // volume is still whole in memory, and a block protocol has no moment at
    // which a whole-volume copy would be the natural write.
    if (!mediaFileIsOurs(paths_[drive], mounted_[drive])) {
        foreign_[drive].store(true, std::memory_order_release);
        log().warn("VSDrive", "drive " + std::to_string(drive + 1) + ": " + paths_[drive] +
                              " was changed by another program; POM2 does not write into it, "
                              "and this drive refuses writes until it is opened again (said once)");
        return false;
    }
    std::FILE* file = liveFile(drive);
    bool ok = file && writable_[drive] && block < imageBlocks(drive) &&
              std::fseek(file, static_cast<long>(block * 512), SEEK_SET) == 0 &&
              std::fwrite(data, 1, 512, file) == 512 &&
              std::fflush(file) == 0;
    // Durable before it counts as written (the media layer's commit rule):
    // flushed to the OS was not on the disk.
#if defined(_WIN32)
    if (ok) ok = _commit(_fileno(file)) == 0;
#else
    if (ok) ok = ::fsync(fileno(file)) == 0;
#endif
    if (ok) noteOwnBlockWrite(paths_[drive]);
    return ok;
}

// What this process left at `path`, for the next `mediaFileIsOurs` — here
// and in any other mount of the same image. Time and size only: the file is
// not read back (up to 32 MiB per 512-byte block), so a later `touch` of it
// reads as a change, the safe side.
void VsDriveProtocol::noteOwnBlockWrite(const std::string& path)
{
    const MediaFileStamp stamp = stampMediaFile(path, /*withHash=*/false);
    if (!stamp.known) return;
    auto& order = detail::MediaCommitOrder::instance();
    std::lock_guard<std::mutex> lk(order.m);
    order.own[mediaPathKey(path)] = stamp;
}

void VsDriveProtocol::respond(std::vector<uint8_t>& replies)
{
    const uint8_t cmd = packet_[1];
    const size_t drive = cmd == 1 ? 0 : static_cast<size_t>((cmd - 2) >> 1);
    const uint32_t block = static_cast<uint32_t>(packet_[2] | packet_[3] << 8);
    const bool inRange = block < imageBlocks(drive);
    std::array<uint8_t, 512> data{};

    if (cmd & 1) {
        const bool ok = inRange;
        if (ok) std::copy_n(images_[drive].begin() + static_cast<std::ptrdiff_t>(block) * 512,
                            512, data.begin());
        // $01 carries no date/time: the 4-byte echo and its checksum only.
        const size_t headerLen = cmd == 1 ? 4 : 8;
        std::array<uint8_t, 8> header{};
        for (size_t i = 0; i < 4; ++i) header[i] = packet_[i];
        // The host's calendar: outside the machine, like a clock card's.
        const auto date = prodosDateTime();
        if (cmd != 1) for (size_t i = 0; i < 4; ++i) header[i + 4] = date[i];
        replies.insert(replies.end(), header.begin(), header.begin() + headerLen);
        replies.push_back(static_cast<uint8_t>(checksum(header.data(), headerLen) + !ok));
        if (ok) {
            replies.insert(replies.end(), data.begin(), data.end());
            replies.push_back(checksum(data.data(), data.size()));
        }
    } else {
        const uint8_t dataXor = checksum(packet_.data() + 5, 512);
        const bool valid = packet_[517] == dataXor;
        // A foreign file refuses at once; with a sink, the commit that found
        // it out was the writer's, and the write it carried is lost — the
        // client was told "written" for it (VsDriveTransport.cpp).
        bool ok = valid && inRange && writable_[drive] && !foreignFile(drive);
        // Without a sink the file comes first: a refused commit must leave
        // the memory copy as the client believes it is.
        if (ok && !writeSink_) ok = commitBlock(drive, block, packet_.data() + 5);
        if (ok) {
            std::copy_n(packet_.begin() + 5, 512,
                        images_[drive].begin() + static_cast<std::ptrdiff_t>(block) * 512);
            if (writeSink_) ok = writeSink_(drive, block, packet_.data() + 5);
        }
        // In place on the host file: a rewind must not cross it (CLAUDE.md).
        if (ok) noteMediaWrite();
        replies.insert(replies.end(), packet_.begin(), packet_.begin() + 4);
        replies.push_back(static_cast<uint8_t>(dataXor + !ok));
    }
}

} // namespace pom2
