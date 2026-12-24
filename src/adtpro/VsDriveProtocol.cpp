// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "adtpro/VsDriveProtocol.h"

#include "AtomicFileReplace.h"  // writeFileAtomic: a copy is published, never over a file
#include "Block512Backing.h"   // pom2::noteMediaWrite
#include "HostClock.h"
#include "Logger.h"
#include "MediaNotch.h"        // mediaFileIsReadOnly: a notch set while served
#include "MediaRescue.h"       // the host's rescue folder, and the last copy
#include "TwoImgHeader.h"
#include "PersistentFs.h"
#include "Utf8Path.h"

#include <sys/stat.h>
#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <utility>

namespace pom2 {
namespace {

uint8_t checksum(const uint8_t* data, size_t count)
{
    uint8_t sum = 0;
    for (size_t i = 0; i < count; ++i) sum ^= data[i];
    return sum;
}

// `machinePeer`: the Apple II inside POM2, on the CPU thread — it reads the
// machine's host clock, which is a recording's own while one runs
// (HostClock.h). A REAL Apple II is served on the ADT thread and gets the
// calendar: the recording's clock is the emulated machine's, read from
// Memory with no lock from there (bug hunt 2026-12-19).
std::array<uint8_t, 4> prodosDateTime(bool machinePeer)
{
    const std::tm local = machinePeer ? hostLocalTimeNow() : localTimeOf(std::time(nullptr));
    const uint16_t clock = static_cast<uint16_t>(local.tm_min | local.tm_hour << 8);
    const uint16_t date = static_cast<uint16_t>(local.tm_mday |
        (local.tm_mon + 1) << 5 | ((local.tm_year + 1900) % 100) << 9);
    return {static_cast<uint8_t>(clock), static_cast<uint8_t>(clock >> 8),
            static_cast<uint8_t>(date), static_cast<uint8_t>(date >> 8)};
}

// Definitely not there (a stat that fails for another reason — a permission,
// a stick being re-mounted — is not taken for a removal).
bool fileIsGone(const std::string& path)
{
    std::error_code ec;
    return std::filesystem::symlink_status(pom2::fsPath(path), ec).type() ==
           std::filesystem::file_type::not_found;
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
        // 32 MiB of blocks and a 2IMG's header and trailer at most.
        if (length < 512 || length > 65536L * 512L + (1L << 20)) {
            std::fclose(file);
            error = "Drive " + std::to_string(i + 1) + ": " + paths[i] +
                    " is not a ProDOS volume of 1 to 65536 blocks (its size is wrong).";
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
        Layout layout;
        std::string reason;
        if (!volumeLayout(paths[i], image.data(), image.size(), image.size(), layout, reason)) {
            std::fclose(file);
            error = "Drive " + std::to_string(i + 1) + ": " + paths[i] + " " + reason;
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
        offset_[i] = layout.offset;
        blocks_[i] = layout.blocks;
        // A 2IMG that says it is locked is served read-only whatever the
        // file's own bit says, as every loader of POM2 takes it.
        writable_[i] = writable && !layout.locked;
        readOnly_[i] = !writable_[i];
        paths_[i] = paths[i];
        std::lock_guard<std::mutex> lk(divertMtx_);
        target_[i] = paths[i];
    }
    holdToken_ = std::make_shared<int>(0);
    error.clear();
    resetPacket();
    return true;
}

bool VsDriveProtocol::volumeLayout(const std::string& path, const uint8_t* file, std::size_t have,
                                   uint64_t length, Layout& out, std::string& reason)
{
    const auto rd32 = [file](std::size_t o) {
        return static_cast<uint32_t>(file[o]) | (static_cast<uint32_t>(file[o + 1]) << 8) |
               (static_cast<uint32_t>(file[o + 2]) << 16) | (static_cast<uint32_t>(file[o + 3]) << 24);
    };
    std::string ext = pom2::utf8(pom2::fsPath(path).extension());
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    out = Layout{};
    if (have >= 64 && std::memcmp(file, "2IMG", 4) == 0) {
        const uint32_t format = rd32(12);
        if (format == 0) {
            reason = "is a 2IMG image in DOS 3.3 sector order: a drive of the Apple II needs ProDOS "
                     "block order (a .po or .hdv file, or a ProDOS-order .2mg).";
            return false;
        }
        if (format != 1) {
            reason = "is a 2IMG image of raw disk nibbles, not of ProDOS blocks: it cannot be a drive "
                     "of the Apple II.";
            return false;
        }
        const uint64_t offset = rd32(24);
        const uint64_t bytes = twoImgDataLength(file);
        // 52: the shorter header some tools write, as the drives take it.
        if (offset < 52 || bytes < 512 || bytes % 512 != 0 || bytes > 65536ull * 512ull ||
            offset + bytes > length) {
            reason = "is a damaged 2IMG image (its header does not describe 1 to 65536 blocks "
                     "inside the file).";
            return false;
        }
        out.offset = static_cast<std::size_t>(offset);
        out.blocks = static_cast<uint32_t>(bytes / 512);
        out.locked = (rd32(16) & 0x80000000u) != 0;
        return true;
    }
    // By its name, what a plain file cannot say for itself: POM2's own
    // convention (DiskImage.h) and every other tool's.
    // An 800 KB `.dsk` is a 3.5" disk: blocks, as a drive takes it.
    if (ext == ".d13" || ((ext == ".dsk" || ext == ".do") && length == 143360)) {
        reason = "is a floppy image in DOS 3.3 sector order (" + ext + "): a drive of the Apple II "
                 "needs ProDOS block order (a .po, .hdv or .2mg file).";
        return false;
    }
    if (ext == ".nib" || ext == ".nb2" || ext == ".woz" || ext == ".moof" || ext == ".a2r") {
        reason = "is a nibble or flux image (" + ext + "), not ProDOS blocks: it cannot be a drive of "
                 "the Apple II (a .po, .hdv or .2mg file can).";
        return false;
    }
    if (ext == ".2mg" || ext == ".2img") {
        reason = "is named as a 2IMG image and has no 2IMG header.";
        return false;
    }
    if (length < 512 || length % 512 != 0 || length > 65536ull * 512ull) {
        reason = "is not a ProDOS volume of 1 to 65536 blocks (its size is not a whole number of "
                 "512-byte blocks).";
        return false;
    }
    out.blocks = static_cast<uint32_t>(length / 512);
    return true;
}

std::string VsDriveProtocol::volumeProblem(const std::string& path)
{
    std::error_code ec;
    const auto fsp = pom2::fsPath(path);
    if (!std::filesystem::exists(fsp, ec)) return "does not exist.";
    if (!std::filesystem::is_regular_file(fsp, ec)) return "is not a file.";
    const auto length = std::filesystem::file_size(fsp, ec);
    if (ec) return "cannot be read.";
    uint8_t head[64] = {};
    std::size_t have = 0;
    if (std::FILE* f = pom2::fopenUtf8(path, "rb")) {
        have = std::fread(head, 1, sizeof head, f);
        std::fclose(f);
    } else {
        return "cannot be opened.";
    }
    Layout layout;
    std::string reason;
    volumeLayout(path, head, have, length, layout, reason);
    return reason;
}

std::FILE* VsDriveProtocol::liveFile(std::size_t drive)
{
    // The commit thread is the only writer of target_: read here unlocked.
    const std::string& target = target_[drive];
    // A diverted drive whose copy could not be opened after it was written
    // (divert): tried again at each commit.
    if (!files_[drive] && diverted_[drive] && writable_[drive])
        files_[drive] = pom2::fopenUtf8(target, "r+b");
    std::FILE* f = files_[drive];
#if !defined(_WIN32)
    if (!f || target.empty()) return f;
    struct stat open{}, named{};
    if (::fstat(fileno(f), &open) != 0 || ::stat(target.c_str(), &named) != 0)
        return f;
    if (open.st_dev == named.st_dev && open.st_ino == named.st_ino) return f;
    std::FILE* fresh = pom2::fopenUtf8(target, writable_[drive] ? "r+b" : "rb");
    if (!fresh) return f;
    // Followed only when it is the same size as the copy being served. The
    // range the guest sees is the copy's (respond, imageBlocks), and until
    // 2026-12-04 this re-read the size into the counter respond tested — a
    // larger replacement let a guest read and write past the copy's end, and
    // that counter was written here, on the writer thread, while the CPU
    // thread read it. A file of another size is another volume: the old
    // handle is kept, and its blocks keep going to the inode it names. (A
    // stranger's file of another size never gets here: commitBlock diverts
    // first. This is a replacement this process recorded as its own.)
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
        log().warn("VSDrive", "drive " + std::to_string(drive + 1) + ": " + target +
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
    offset_.fill(0);
    blocks_.fill(0);
    refusedReplacement_.fill(false);
    mounted_.fill(MediaFileStamp{});
    for (auto& f : foreign_) f.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lk(divertMtx_);
        target_ = {};
        diverted_.fill(false);
    }
    divertFailing_.fill(false);
    holdToken_.reset();   // the copies it held are free again
    writable_.fill(false);
    readOnly_.fill(false);
    paths_ = {};
    resetPacket();
}

std::string VsDriveProtocol::divertedTo(std::size_t drive) const
{
    if (drive >= target_.size()) return {};
    std::lock_guard<std::mutex> lk(divertMtx_);
    return diverted_[drive] ? target_[drive] : std::string{};
}

std::string VsDriveProtocol::servedPath(std::size_t drive) const
{
    if (drive >= target_.size()) return {};
    std::lock_guard<std::mutex> lk(divertMtx_);
    return diverted_[drive] ? target_[drive] : paths_[drive];
}

std::vector<uint8_t> VsDriveProtocol::snapshot(std::size_t drive)
{
    // Sized (and its pages touched) before the lock: the CPU thread waits on
    // imageMtx_ only for the copy itself, never for 32 MiB of page faults.
    std::vector<uint8_t> out(images_[drive].size());
    std::lock_guard<std::mutex> lk(imageMtx_);
    std::copy(images_[drive].begin(), images_[drive].end(), out.begin());
    return out;
}

bool VsDriveProtocol::rescueUnsaved(std::size_t drive, const std::string& why)
{
    if (drive >= images_.size() || images_[drive].empty() || !writable_[drive]) return false;
    return rescueMediumBytes(servedPath(drive), snapshot(drive), /*ext=*/"", /*suffix=*/"",
                             "VSDrive", why).written;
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
    if (drive >= files_.size() || !writable_[drive] || block >= imageBlocks(drive)) return false;
    // Recognised, or not written at all (CLAUDE.md, "A commit never replaces
    // a file it does not recognise"; bug hunt 2026-12-04): the file must still
    // be what `open` read, or what a commit of THIS process last left there —
    // this protocol's own writes (noteOwnBlockWrite below) and any other
    // mount's, such as an HDV card's autosave of the same image, which
    // commits by atomic replace and records itself in the shared `own`
    // stamp. A file another program wrote is left byte-identical, and so is
    // one that is gone (the open handle names an unlinked inode: a block
    // written there is lost at close).
    //
    // Until 2026-12-04 such a drive then refused every write — and with the
    // emulated Super Serial Card's queue (AdtMachineTransport.cpp: the engine's worker), the writes
    // the guest had already been told were done, still queued behind the one
    // that found out, were dropped. Now the drive is DIVERTED, the floppies'
    // and hard disks' rule (MediaAutosave.h "External change",
    // Block512Backing.cpp): the memory copy — every write answered so far,
    // committed or queued — goes whole to a new file beside the image, and
    // this block and every later one follow it there.
    std::string why;
    if (!diverted_[drive]) {   // commit thread: its own writes, read unlocked
        if (foreignFile(drive))   // a diversion that failed, tried again: never the image
            why = "was changed or removed by another program while VSDrive served it";
        else if (fileIsGone(paths_[drive]))
            why = "was removed while VSDrive served it";
        else if (!mediaFileIsOurs(paths_[drive], mounted_[drive]))
            why = "was changed by another program while VSDrive served it";
        // The notch set while it is served (from outside POM2: its own
        // tick refuses a served file, StorageCoordinator_Notch.cpp): a
        // write-protected file is not written into. The Apple was already
        // told this block is written, so the volume goes to a copy, as for
        // any file that is no longer this server's to write.
        else if (mediaFileIsReadOnly(paths_[drive]))
            why = "was write-protected while VSDrive served it";
    } else {
        // The copy is a file like any other (Block512Backing.cpp, the same
        // test): rewritten or removed by another program, it is left as it
        // is, and the volume goes whole to a fresh copy.
        if (fileIsGone(target_[drive]))
            why = "had its copy " + target_[drive] + " removed";
        else if (!mediaFileIsOurOwnWrite(target_[drive]))
            why = "had its copy " + target_[drive] + " changed by another program";
    }
    if (!why.empty() && !divert(drive, why)) return false;

    std::FILE* file = liveFile(drive);
    bool ok = file &&
              std::fseek(file, static_cast<long>(offset_[drive] + std::size_t(block) * 512), SEEK_SET) == 0 &&
              std::fwrite(data, 1, 512, file) == 512 &&
              std::fflush(file) == 0;
    // Durable before it counts as written (the media layer's commit rule):
    // flushed to the OS was not on the disk.
#if defined(_WIN32)
    if (ok) ok = _commit(_fileno(file)) == 0;
#else
    if (ok) ok = ::fsync(fileno(file)) == 0;
#endif
    if (ok) noteOwnBlockWrite(target_[drive]);
    return ok;
}

bool VsDriveProtocol::divert(std::size_t drive, const std::string& why)
{
    namespace fs = std::filesystem;
    const std::string& image = paths_[drive];
    const std::string label = "drive " + std::to_string(drive + 1) + ": " + image + " " + why;
    // The image itself is never written again by this open, whatever follows.
    foreign_[drive].store(true, std::memory_order_release);

    // Everything the guest was told is written, whether its commit already
    // ran or still waits in the transport's queue: the memory copy holds it.
    const std::vector<uint8_t> volume = snapshot(drive);

    // Beside the image first, with the diversion's own name; then the host's
    // rescue folder (MediaRescue.h), for a folder that cannot take it (read-
    // only, full, unplugged). Never over an existing file: the publish is
    // exclusive (writeFileAtomic, replaceExisting=false).
    const fs::path imagePath = pom2::fsPath(image);
    std::string copy, failures;
    for (int attempt = 0; attempt < 2 && copy.empty(); ++attempt) {
        fs::path target;
        if (attempt == 0) {
            target = pom2::fsPath(detail::divertedSiblingFor(image));
        } else {
            const std::string fallback = mediaRescueFallbackDir();
            if (fallback.empty()) break;
            std::error_code mk;
            fs::create_directories(pom2::fsPath(fallback), mk);
            std::string stem = pom2::utf8(imagePath.stem());
            if (stem.empty()) stem = "vsdrive";
            target = detail::rescueNameIn(pom2::fsPath(fallback), stem,
                                          pom2::utf8(imagePath.extension()), "");
        }
        const std::string name = pom2::utf8(target);
        // Held by this open before its first byte lands ("one image, one
        // drive": nothing else mounts the copy while this server saves to it).
        holdMediaSideFile(name, holdToken_);
        std::error_code ec;
        if (pom2::writeFileAtomic(target, volume.data(), volume.size(), ec,
                                  /*replaceExisting=*/false)) {
            copy = name;
        } else {
            unholdMediaSideFile(name, holdToken_);
            failures += (failures.empty() ? "" : "; ") + name + ": " +
                        (ec ? ec.message() : std::string("write failed"));
        }
    }
    if (copy.empty()) {
        // Visible, not silent; and not repeated at every retry.
        if (!divertFailing_[drive])
            log().error("VSDrive", label + ". POM2 does not write into it, and the copy of the "
                        "guest's volume could not be written either (" + failures + "). The "
                        "guest's writes are kept in memory and the copy is tried again; "
                        "stopping VSDrive saves them a last time if it can.");
        divertFailing_[drive] = true;
        return false;
    }
    divertFailing_[drive] = false;
    noteOwnMediaWrite(copy, volume.data(), volume.size());   // the copy's next commit knows it
    markPersistentStateDirty();

    // The writes to come go to the copy.
    if (files_[drive]) std::fclose(files_[drive]);
    files_[drive] = pom2::fopenUtf8(copy, "r+b");   // null: liveFile tries again
    refusedReplacement_[drive] = false;
    std::string previous;
    {
        std::lock_guard<std::mutex> lk(divertMtx_);
        if (diverted_[drive]) previous = target_[drive];
        target_[drive] = copy;
        diverted_[drive] = true;
    }
    // An abandoned copy is another program's now (MediaAutosave.h).
    if (!previous.empty()) unholdMediaSideFile(previous, holdToken_);
    log().warn("VSDrive", label + ". It was left as it is; the volume as the guest sees it "
               "(every write it was told succeeded) was saved to " + copy +
               ", and this drive's writes go there from now on. VSDrive serves the changed "
               "file again only when it is started on it.");
    return true;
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
        if (ok) std::copy_n(images_[drive].begin() +
                                static_cast<std::ptrdiff_t>(offset_[drive] + std::size_t(block) * 512),
                            512, data.begin());
        // $01 carries no date/time: the 4-byte echo and its checksum only.
        const size_t headerLen = cmd == 1 ? 4 : 8;
        std::array<uint8_t, 8> header{};
        for (size_t i = 0; i < 4; ++i) header[i] = packet_[i];
        // The host's calendar: outside the machine, like a clock card's.
        const auto date = prodosDateTime(notesMachineWrites_);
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
        // A file another program changed does not refuse the write: the
        // commit diverts the drive to a copy beside it (commitBlock), on the
        // writer's thread with a sink, here without one.
        bool ok = valid && inRange && writable_[drive];
        // Without a sink the file comes first: a refused commit must leave
        // the memory copy as the client believes it is.
        if (ok && !writeSink_) ok = commitBlock(drive, block, packet_.data() + 5);
        if (ok) {
            {
                // A diversion copying the volume on the writer's thread
                // (snapshot) never sees half of this block.
                std::lock_guard<std::mutex> lk(imageMtx_);
                std::copy_n(packet_.begin() + 5, 512,
                            images_[drive].begin() +
                                static_cast<std::ptrdiff_t>(offset_[drive] + std::size_t(block) * 512));
            }
            if (writeSink_) ok = writeSink_(drive, block, packet_.data() + 5);
        }
        // In place on the host file: a rewind of the Apple II that wrote it
        // must not cross it (CLAUDE.md). A real Apple II is not rewound.
        if (ok && notesMachineWrites_) noteMediaWrite();
        replies.insert(replies.end(), packet_.begin(), packet_.begin() + 4);
        // [C] ADTPro vsdrivemain.asm WRITEBLK @ 3580637b53fa: the client takes the
        // block as written when this byte equals ITS checksum. After a line error
        // that is packet_[517], or dataXor if the checksum itself was hit: the
        // refusal differs from both (dataXor + 1 alone acknowledged a lost block).
        uint8_t answer = static_cast<uint8_t>(dataXor + !ok);
        if (!ok && answer == packet_[517]) ++answer;
        replies.push_back(answer);
    }
}

} // namespace pom2
