// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtEngine — see AdtEngine.h. Every protocol rule below is ADTPro's own
// server ([D] `src/org/adtpro/CommsThread.java` @ ADTPro 3580637b) unless
// the comment says otherwise; the method each rule comes from is named.
#include "adtpro/AdtEngine.h"

#include "MediaAutosave.h"
#include "ServedMediaFiles.h"

#include "adtpro/AdtNibble.h"
#include "SectorOrderSniff.h"
#include "AtomicFileReplace.h"
#include "Logger.h"
#include "MediaNotch.h"
#include "MediaRescue.h"
#include "TwoImgHeader.h"
#include "ThreadGuard.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace pom2 {
namespace {

namespace fs = std::filesystem;

// The command bytes are the client's letters with the high bit set.
// [C] ADTPro client const.i `CHR_x = _'x'`, applechr.i `_(c) = c | $80`,
// serproto.asm FNREQUEST / BATCHREQUEST (a batch sends CHR_M for CHR_N)
// @ 3580637b; [D] the server's CommsThread.dispatchCommand agrees: `case
// (byte) 205: // "M": Multiple Nibble send`, `case (byte) 206: // "N": Put
// Nibble Disk`. doc/src/site/apt/protocolwide.apt's table says $CD for
// Nibble and $CC for Multiple — against its own letters ('N'|$80 = $CE) and
// against both programs: the table is wrong, and POM2 followed it until
// 2026-12-08 (a single nibble send got no answer, and every disk of a
// batch landed in ONE file, each over the one before).
constexpr uint8_t kEnvelope = 0xC1;   // 'A'
constexpr uint8_t kVsDrive  = 0xC5;   // 'E'
constexpr uint8_t kCmdBatch = 0xC2, kCmdCd = 0xC3, kCmdDir = 0xC4, kCmdFile = 0xC6,
                  kCmdGet = 0xC7, kCmdAck = 0xCB, kCmdMulti = 0xCD, kCmdNibble = 0xCE,
                  kCmdPut = 0xD0, kCmdData = 0xD3, kCmdHome = 0xD8, kCmdSummary = 0xD9, kCmdSize = 0xDA;
constexpr uint8_t kAck = 0x06, kNak = 0x15, kCan = 0x18, kEnq = 0x05;
constexpr std::size_t kBlock = 512;
constexpr std::size_t kTracks = 35;
constexpr std::size_t kDisk140 = 143360;
/// The largest image `get` reads: 65 535 blocks plus a 2IMG header, rounded.
constexpr std::uintmax_t kMaxImageFile = 40u << 20;
/// A disk the Apple sent whole and the folder then refused (it passed the
/// probe at the request: the disk filled up since, the medium went away).
/// The client was told every block arrived, so the bytes are kept — the
/// repo's rule for a medium that dies unsaved (MediaRescue.h): beside the
/// target, else under the user's unsaved-media folder. The line to log.
std::string keepUnsaved(const std::string& target, const std::vector<uint8_t>& disk,
                        const std::error_code& ec)
{
    const std::string why = "Could not save " + target + ": " + ec.message();
    const MediaRescueResult r = rescueMediumBytes(target, disk, "", "", "ADTPro", why);
    return r.path.empty() ? why + " — and no copy could be kept (" + r.error + ")"
                          : why + " — the disk was kept as " + r.path;
}

/// DIR: names per screen ([D] `sendDirectoryWide`, pageLength = 18).
constexpr std::size_t kDirPageLength = 18;

// [C] CRC-16/XMODEM, the client's: crc.asm:24-72 (UPDCRC / MAKETBL, "FLIP BITS"
// = poly $1021, MSB first) and serproto.asm:544-545 (init 0) @ v_2_1_0 =
// 31227fe4. [D] The server's `doCrc` / `makeCrcTable` agree.
uint16_t crc16(const uint8_t* bytes, std::size_t count)
{
    uint16_t crc = 0;
    for (std::size_t i = 0; i < count; ++i) {
        crc ^= static_cast<uint16_t>(bytes[i] << 8);
        for (int bit = 0; bit < 8; ++bit)
            crc = static_cast<uint16_t>((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    }
    return crc;
}

/// A data packet ('S'), RLE-encoded page by page ([D] `sendPacketWide`;
/// [C] the client's SENDWIDE serproto.asm:542-600 and RECVWIDE RW1/RW2
/// :494-512 + UNDIFFWide @ v_2_1_0; [B] protocolwide.apt:558-572):
/// each byte is the difference from the one before; a zero difference is
/// followed by where the run ends in the page (0 = its end).
std::vector<uint8_t> dataPacket(const uint8_t* bytes, std::size_t size, uint32_t block)
{
    const auto lo = static_cast<uint8_t>(size), hi = static_cast<uint8_t>(size >> 8);
    std::vector<uint8_t> out{kEnvelope, lo, hi, kCmdData,
                             static_cast<uint8_t>(kEnvelope ^ lo ^ hi ^ kCmdData),
                             static_cast<uint8_t>(block), static_cast<uint8_t>(block >> 8)};
    out.reserve(size * 2 + 9);
    uint8_t prev = 0;
    for (std::size_t base = 0; base < size; base += 256) {
        for (std::size_t pos = 0; pos < 256;) {
            const uint8_t value = bytes[base + pos];
            const auto delta = static_cast<uint8_t>(value - prev);
            prev = value;
            out.push_back(delta);
            ++pos;
            if (delta == 0) {
                while (pos < 256 && bytes[base + pos] == value) ++pos;
                out.push_back(static_cast<uint8_t>(pos));
            }
        }
    }
    const uint16_t crc = crc16(bytes, size);
    out.push_back(static_cast<uint8_t>(crc));
    out.push_back(static_cast<uint8_t>(crc >> 8));
    return out;
}

std::string upper(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

bool endsWith(const std::string& s, const char* tail)
{
    const std::size_t n = std::strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

/// A Windows DOS-device name (`CON`, `PRN`, `AUX`, `NUL`, `COM1`-`COM9`,
/// `LPT1`-`LPT9`, any case, any extension): there `LPT1.DSK` opens the port,
/// not a file. ProDOSVolume.cpp's `isDosDeviceStem` rule, plus trailing spaces
/// (Windows drops them).
bool dosDeviceName(const std::string& name)
{
    std::string stem = name.substr(0, name.find('.'));
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    for (char& c : stem)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL") return true;
    return stem.size() == 4 && stem[3] >= '1' && stem[3] <= '9' &&
           (stem.compare(0, 3, "COM") == 0 || stem.compare(0, 3, "LPT") == 0);
}

/// One path component a client may name: no separator, no drive, no dot
/// entry, no DOS device (the fence, AdtEngine.h). The device names are
/// refused on every host, so a folder behaves the same everywhere.
bool safeLeaf(const std::string& name)
{
    if (name.empty() || name == "." || name == "..") return false;
    for (char c : name)
        if (c == '/' || c == '\\' || c == ':' || static_cast<unsigned char>(c) < 0x20) return false;
    return !dosDeviceName(name);
}

/// `name` in `dir`: the exact name first, else the one name that matches it
/// whatever its case (the Apple's keyboard types capitals; the host's files
/// are often lower case). Empty when neither exists.
fs::path findInFolder(const fs::path& dir, const std::string& name)
{
    std::error_code ec;
    const fs::path exact = dir / fsPath(name);
    if (fs::is_regular_file(exact, ec)) return exact;
    const std::string want = upper(name);
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        if (upper(utf8(it->path().filename())) == want) return it->path();
    }
    return {};
}

/// `target` is a file something of this POM2 writes into: one of `volumes`
/// (this engine's own VSDrive volumes, by their opened names), a file an
/// ADT server of this process serves, one a drive holds, or a side file a
/// drive or a diverted VSDrive saves into (`.guest-…`, `.recovered.woz`:
/// heldMediaSideFiles). Without the last, a Put named after a diverted
/// volume's copy replaced the guest's writes (bug hunt 2026-12-09).
/// File I/O: the worker's thread.
bool inUseHere(const std::string& target, const std::array<std::string, 2>& volumes)
{
    std::error_code ec;
    for (const std::string& v : volumes)
        if (!v.empty() && fs::equivalent(fsPath(target), fsPath(v), ec) && !ec) return true;
    if (mediaFileServed(target) || mediaFileHeldByDrive(target)) return true;
    for (const std::string& side : heldMediaSideFiles()) {
        if (fs::equivalent(fsPath(side), fsPath(target), ec) && !ec) return true;
        if (mediaPathKey(side) == mediaPathKey(target)) return true;
    }
    return false;
}

bool isInside(const fs::path& root, const fs::path& p)
{
    auto r = root.begin(), q = p.begin();
    for (; r != root.end(); ++r, ++q)
        if (q == p.end() || *r != *q) return false;
    return true;
}

// A 140 KB disk's two sector orders: ProDOS-order sector p of a track is
// DOS-order sector kDosForProdos[p] — the same map as DiskBuilder's
// kDosIndexForPhysical / kProdosIndexForPhysical, composed.
constexpr int kDosForProdos[16] = {0, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 15};

std::vector<uint8_t> dosToProdosOrder(const std::vector<uint8_t>& dos)
{
    std::vector<uint8_t> out(dos.size());
    for (std::size_t t = 0; t < dos.size() / 4096; ++t)
        for (int p = 0; p < 16; ++p)
            std::copy_n(dos.begin() + static_cast<std::ptrdiff_t>(t * 4096 + kDosForProdos[p] * 256), 256,
                        out.begin() + static_cast<std::ptrdiff_t>(t * 4096 + p * 256));
    return out;
}

std::vector<uint8_t> prodosToDosOrder(const std::vector<uint8_t>& po)
{
    std::vector<uint8_t> out(po.size());
    for (std::size_t t = 0; t < po.size() / 4096; ++t)
        for (int p = 0; p < 16; ++p)
            std::copy_n(po.begin() + static_cast<std::ptrdiff_t>(t * 4096 + p * 256), 256,
                        out.begin() + static_cast<std::ptrdiff_t>(t * 4096 + kDosForProdos[p] * 256));
    return out;
}

/// What a client gets for an image ([D] `queryFileSizeWide`; [B]
/// protocolwide.apt:112-118, [C] QUERYFNREPLY serproto.asm:166-177 @
/// v_2_1_0: size lo, hi, then rc): 0 found, 2 missing, 4 not a disk image
/// ADTPro can send.
struct LoadedImage { uint8_t rc = 2; std::vector<uint8_t> blocks; std::string name; };

LoadedImage loadImage(const fs::path& file)
{
    LoadedImage out;
    std::error_code ec;
    if (file.empty() || !fs::is_regular_file(file, ec)) return out;
    out.name = utf8(file.filename());
    const auto size = fs::file_size(file, ec);
    out.rc = 4;
    if (ec || size == 0 || size > kMaxImageFile) return out;
    std::vector<uint8_t> bytes(static_cast<std::size_t>(size));
    std::ifstream in(file, std::ios::binary);
    if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        return out;
    std::string ext = utf8(file.extension());
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::vector<uint8_t> blocks;
    if (ext == ".dsk" || ext == ".do" || ext == ".po" || ext == ".hdv") {
        // A 5.25" image by its contents, its name where they do not say, as a
        // drive reads it (and [D] ADTPro's own server, AppleCommander's Disk);
        // any other size is blocks: an 800 KB .dsk is a 3.5" disk.
        const bool byName = ext == ".po" || ext == ".hdv";
        blocks = bytes.size() == kDisk140 && !sectorOrderIsProdos(bytes.data(), bytes.size(), byName)
                     ? dosToProdosOrder(bytes) : std::move(bytes);
    } else if (ext == ".2mg" || ext == ".2img") {
        // [B] 2IMG (GS WorldView, Summer 2003): "2IMG" magic, image format
        // at $0C (0 DOS order, 1 ProDOS order, 2 nibbles), data offset at
        // $18, data length at $1C (twoImgDataLength repairs a zero).
        if (bytes.size() < 64 || std::memcmp(bytes.data(), "2IMG", 4) != 0) return out;
        auto rd32 = [&](std::size_t at) {
            return static_cast<uint32_t>(bytes[at] | (bytes[at + 1] << 8) | (bytes[at + 2] << 16) |
                                         (static_cast<uint32_t>(bytes[at + 3]) << 24));
        };
        const uint32_t format = rd32(0x0C), offset = rd32(0x18), length = twoImgDataLength(bytes.data());
        if (format > 1 || offset > bytes.size() || length > bytes.size() - offset) return out;
        blocks.assign(bytes.begin() + offset, bytes.begin() + offset + length);
        if (format == 0) {
            if (blocks.size() != kDisk140) return out;
            blocks = dosToProdosOrder(blocks);
        }
    } else {
        return out;
    }
    if (blocks.empty() || blocks.size() % kBlock != 0 || blocks.size() / kBlock > 65535) return out;
    out.blocks = std::move(blocks);
    out.rc = 0;
    return out;
}

} // namespace

AdtEngine::AdtEngine() = default;

AdtEngine::~AdtEngine() { close(); }

bool AdtEngine::open(const Config& config, std::string& error, Log log)
{
    close();
    {
        // The window reads these every frame (vsDrivePath, vsDriveReadOnly)
        // under mtx_: written under it too, or a Start raced them (bug hunt
        // 2026-12-09). vs_ itself is opened below with vsOpen_ false, which
        // keeps every reader off it until it is ready.
        std::lock_guard<std::mutex> lk(mtx_);
        config_ = config;
        vsOpen_ = false;
        closedPaths_ = {};
    }
    log_ = std::move(log);
    // A folder that is not there is said now, on the host — not minutes
    // later on the Apple II as an empty listing or a refused Send.
    if (!config_.folder.empty()) {
        std::error_code ec;
        if (!fs::is_directory(fsPath(config_.folder), ec)) {
            error = "The disk folder " + config_.folder +
                    (fs::exists(fsPath(config_.folder), ec) ? " is a file, not a folder." : " does not exist.");
            return false;
        }
    }
    if (!config_.volumes[0].empty() || !config_.volumes[1].empty()) {
        if (!vs_.open(config_.volumes, config_.readOnly, error)) return false;
        vs_.setNotesMachineWrites(config_.peerIsEmulated);
        vs_.setWriteSink([this](std::size_t drive, uint32_t block, const uint8_t* data) {
            // Called from vs_.feed, inside byteLocked: mtx_ is held.
            Pending p{drive, block, {}};
            std::copy_n(data, p.data.size(), p.data.begin());
            writes_.push_back(p);
            cv_.notify_one();
            return true;
        });
        std::lock_guard<std::mutex> lk(mtx_);
        vsOpen_ = true;
    }
    {
        std::lock_guard<std::mutex> lk(mtx_);
        stop_ = false;
        jobs_.clear();
        writes_.clear();
        resetParseLocked();
        ctx_ = Context::None;
        waiting_ = false;
        inbox_.clear();
        outbox_.clear();
        pause_ = 0.0;
        loaderTail_ = false;
        cwd_.clear();
        files_.clear();
        cachedName_.clear();
        cachedImage_.clear();
        putDone_ = false;
        silence_ = 0.0;
        heard_ = false;
        forgetTrackEndLocked();
        status_ = Status{};
        divertedSeen_ = {};
        status_.activity = "Waiting for the Apple II";
        status_.folder = config_.folder;
    }
#ifdef __EMSCRIPTEN__
    // No pthreads in the browser: a std::thread there aborts the module.
    // The window does not offer the server there; this refuses any caller.
    const bool started = false;
    error = "The ADTPro server is not available in the browser.";
#else
    const bool started = startGuardedThread(worker_, "ADTPro", [this] { runWorker(); });
    if (!started) error = "The ADTPro server could not start: the system refused a thread.";
#endif
    if (!started) {
        // The volumes opened above are let go: nobody would write them back.
        bool wasOpen = false;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            wasOpen = vsOpen_;
            vsOpen_ = false;
        }
        if (wasOpen) vs_.close();
        return false;
    }
    open_ = true;
    if (log_) {
        std::string what = "ADTPro server ready";
        if (!config_.folder.empty()) what += ", folder " + config_.folder;
        if (vsOpen_) what += ", VSDrive on";
        log_(what);
    }
    return true;
}

void AdtEngine::close()
{
    if (!worker_.joinable() && !open_) return;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        stop_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
    bool wasOpen = false;
    {
        // Kept past the close: the settings name the guest's volume, the
        // `.guest-…` copy when a write had to be diverted. vsOpen_ falls in
        // the same lock, so no reader reaches vs_ while it closes (serve()
        // ending on its own — an unplugged adapter — closes with the window
        // still polling; bug hunt 2026-12-09).
        std::lock_guard<std::mutex> lk(mtx_);
        wasOpen = vsOpen_;
        if (wasOpen)
            for (std::size_t d = 0; d < closedPaths_.size(); ++d)
                closedPaths_[d] = config_.volumes[d].empty() ? std::string{} : vs_.servedPath(d);
        vsOpen_ = false;
        // open_ falls in the same lock, BEFORE vs_.close(): a feed() racing
        // the close (the Ethernet Stop runs on the UI thread while the CPU
        // thread still feeds the backend) must not reach vs_ while it clears
        // its images (bug hunt 2026-12-17).
        open_ = false;
    }
    if (wasOpen) vs_.close();
}

// ── the worker ───────────────────────────────────────────────────────────

void AdtEngine::post(std::function<void()> job)
{
    waiting_ = true;
    jobs_.push_back(std::move(job));
    cv_.notify_one();
}

void AdtEngine::finishJobLocked()
{
    waiting_ = false;
    while (!waiting_ && !inbox_.empty()) {
        const uint8_t b = inbox_.front();
        inbox_.pop_front();
        byteLocked(b);
    }
}

void AdtEngine::runWorker()
{
    std::unique_lock<std::mutex> lk(mtx_);
    for (;;) {
        cv_.wait(lk, [this] { return stop_ || !jobs_.empty() || !writes_.empty(); });
        if (!writes_.empty()) {
            // A VSDrive write the Apple was told is done: into the file, in
            // order, off every lock (the transports' writer, moved here).
            const Pending p = writes_.front();
            lk.unlock();
            const bool ok = vs_.commitBlock(p.drive, p.block, p.data.data());
            lk.lock();
            if (ok) {
                writes_.pop_front();
                commitFailing_ = false;
                // A diversion is said where the user looks: the status (the
                // window's events, whatever the Apple II) and the log.
                if (p.drive < divertedSeen_.size()) {
                    const std::string copy = vs_.divertedTo(p.drive);
                    if (!copy.empty() && copy != divertedSeen_[p.drive]) {
                        divertedSeen_[p.drive] = copy;
                        status_.notice = "Drive " + std::to_string(p.drive + 1) + ": " +
                                         config_.volumes[p.drive] +
                                         " was changed, write-protected or removed by another program. "
                                         "It was left as it is: what the Apple II writes is now saved in " +
                                         copy + ".";
                        ++status_.notices;
                        if (log_) log_(status_.notice);
                    }
                }
                continue;
            }
            if (!commitFailing_)
                log().warn("ADTPro", "VSDrive drive " + std::to_string(p.drive + 1) + ": block " +
                                     std::to_string(p.block) +
                                     " could not be written to the image (retrying every second)");
            commitFailing_ = true;
            if (stop_) {
                // This drive's volume goes whole to a copy, its queued
                // writes included. The other drive's stay queued: its image
                // may well take them (both were rescued until 2026-12-24).
                writes_.erase(std::remove_if(writes_.begin(), writes_.end(),
                                             [&p](const Pending& q) { return q.drive == p.drive; }),
                              writes_.end());
                lk.unlock();
                vs_.rescueUnsaved(p.drive, "the ADTPro server stopped while its writes still "
                                           "could not be saved");
                lk.lock();
                // Not `break`: the jobs still queued run first (the save of
                // a disk that arrived whole was dropped here).
                continue;
            }
            // A commit that keeps failing must not hold the jobs back: one
            // posted job leaves `waiting_` set, every later byte waits in
            // the inbox, and the whole server stood still until the image's
            // disk had room again (bug hunt 2026-12-08). One job, then the
            // commit is tried again; the second's wait only with none left.
            if (jobs_.empty()) {
                cv_.wait_for(lk, std::chrono::seconds(1), [this] { return stop_ || !jobs_.empty(); });
                if (jobs_.empty()) continue;
            }
            std::function<void()> job = std::move(jobs_.front());
            jobs_.pop_front();
            lk.unlock();
            job();
            lk.lock();
            continue;
        }
        if (!jobs_.empty()) {
            std::function<void()> job = std::move(jobs_.front());
            jobs_.pop_front();
            lk.unlock();
            job();   // file work, then it takes mtx_ itself to answer
            lk.lock();
            continue;
        }
        if (stop_) break;
    }
}

// ── bytes in, bytes out ────────────────────────────────────────────────

void AdtEngine::feed(const uint8_t* bytes, std::size_t count)
{
    std::lock_guard<std::mutex> lk(mtx_);
    // Closed to input as soon as close() begins (stop_ is set under mtx_
    // before the join): a VSDrive write finishing after the worker was joined
    // would be acknowledged to the guest and queued on `writes_`, which no
    // worker commits any more (bug hunt 2026-12-17).
    if (!open_ || stop_) return;
    status_.bytesIn += count;
    // [D] ADTPro's Speediboot worker flushes what it received while it typed
    // the loader (`flushReceiveBuffer` after the last line's pause,
    // CommsThread.Worker.run @ 3580637b) before it serves at full speed: the
    // Apple is in its Monitor meanwhile, and what comes back is no request
    // ($C1, an 'A' echoed, would open an envelope). Dropped here alike.
    if (loaderActiveLocked()) return;
    for (std::size_t i = 0; i < count; ++i) {
        silence_ = 0.0;
        heard_ = true;
        if (waiting_) inbox_.push_back(bytes[i]);
        else byteLocked(bytes[i]);
    }
}

void AdtEngine::take(std::vector<uint8_t>& out, std::size_t room, double seconds)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!open_) return;
    if (seconds > 0.0) {
        pause_ -= seconds;
        if (pause_ <= 0.0) loaderTail_ = false;
        // Silence counts once everything owed to the Apple has left: a long
        // packet at a slow speed is not the client going quiet. Nor is an
        // interval in which something was heard: WHEN in it is not known. All
        // of it was charged to the bytes just fed, so a host stall longer than
        // kStaleEnvelopeSeconds dropped half a request that had only then
        // arrived (2026-12-29).
        const bool heard = heard_;
        heard_ = false;
        if (outbox_.empty() && !waiting_ && !heard) {
            silence_ += seconds;
            if (parse_ != Parse::Idle && silence_ > kStaleEnvelopeSeconds) {
                if (parse_ == Parse::VsDrive && vsOpen_) vs_.resetPacket();
                resetParseLocked();
                ++status_.dropped;
            }
            if (ctx_ != Context::None && silence_ > kStaleTransferSeconds)
                cancelLocked("the Apple II stopped answering");
        }
    }
    while (room > 0 && !outbox_.empty() && pause_ <= 0.0) {
        Chunk& c = outbox_.front();
        const std::size_t n = std::min(room, c.bytes.size() - c.pos);
        out.insert(out.end(), c.bytes.begin() + static_cast<std::ptrdiff_t>(c.pos),
                   c.bytes.begin() + static_cast<std::ptrdiff_t>(c.pos + n));
        c.pos += n;
        room -= n;
        status_.bytesOut += n;
        if (c.pos == c.bytes.size()) {
            pause_ = c.pauseAfter;
            loaderTail_ = c.loader && pause_ > 0.0;
            outbox_.pop_front();
        }
    }
    if (pause_ < 0.0) pause_ = 0.0;
}

void AdtEngine::endOfPacket()
{
    std::lock_guard<std::mutex> lk(mtx_);
    // While a job runs the bytes wait in `inbox_`, unparsed: nothing to cut.
    if (!open_ || stop_ || waiting_) return;
    const bool receiving = ctx_ == Context::Put || ctx_ == Context::Nibble;
    if (parse_ != Parse::Idle) {
        const bool data = parse_ == Parse::DataBlock || parse_ == Parse::DataPages ||
                          parse_ == Parse::DataCrc;
        if (parse_ == Parse::VsDrive && vsOpen_) vs_.resetPacket();
        resetParseLocked();
        ++status_.dropped;
        if (data && receiving) dataRefused_ = true;
    }
    // [C] audproto.asm GETC / aud_receive @ v_2_1_0: the cassette client then
    // waits for ever, and only its Escape key ends it. Said to the user.
    if (receiving && dataRefused_) {
        dataRefused_ = false;
        status_.notice = "A packet of " + ctxName_ + " arrived damaged, and ADTPro's cassette client "
                         "cannot send it again. Press Escape on the Apple II and start the copy again.";
        ++status_.notices;
        if (log_) log_(status_.notice);
        cancelLocked("a damaged packet");
    }
}

/// A data packet of a disk being received that cannot be taken. Only the
/// Ethernet client may be told so. [C] SENDBLKS in the 2.1.0 clients: the
/// Ethernet one (ethproto.asm:575-600) works its page count out again before
/// each try. The serial one (serproto.asm:423-444, adtpro.raw $1F69-$1F87) and
/// the cassette one (audproto.asm, adtproaud.raw $204C) loop on a NAK without
/// it: SENDWIDE left the count at 0, so they send an envelope of length 0 and
/// 256 pages, all of memory, $C000-$CFFF read on the way (screen switches,
/// every card, the Disk II's motor, drive 2 and write switches). The cassette
/// one builds that in memory and overwrites itself. Run on a 6502 from the
/// shipped files, 2026-12-25. Silence is what the serial client recovers from:
/// after its 2 s it sends the packet again, whole (sr.asm SRBAD -> SRCALL).
/// [D] ADTPro's own server sends the NAK to all three; a deliberate difference.
void AdtEngine::refuseDataLocked()
{
    if (config_.datagrams) sendByteLocked(kNak);
    dataRefused_ = true;
    if (++retries_ > kMaxRetries) cancelLocked("too many errors receiving " + ctxName_);
}

void AdtEngine::sendLocked(std::vector<uint8_t> bytes, double pauseAfter, bool loader)
{
    if (bytes.empty() && pauseAfter <= 0.0) return;
    Chunk c;
    c.bytes = std::move(bytes);
    c.pauseAfter = pauseAfter;
    c.loader = loader;
    outbox_.push_back(std::move(c));
}

bool AdtEngine::startLoader(std::string& error)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!open_) { error = "The server is not running."; return false; }
    if (!config_.bootstrap || !config_.bootstrap->complete()) {
        error = "No ADTPro distribution: its loader, ProDOS and client are needed.";
        return false;
    }
    // [D] CommsThread.Worker.run, text processing: CR becomes $8D and ends a
    // line, LF is dropped, every other byte goes as it is; a pause after
    // each line, longer after the first kLoaderSlowLines.
    std::vector<uint8_t> line;
    int lines = 0;
    for (char ch : config_.bootstrap->loader) {
        if (ch == '\n') continue;
        if (ch == '\r') {
            line.push_back(0x8D);
            sendLocked(std::move(line), lines < kLoaderSlowLines ? kLoaderSlowPause : kLoaderPause, true);
            line.clear();
            ++lines;
            continue;
        }
        line.push_back(static_cast<uint8_t>(ch));
    }
    if (!line.empty()) sendLocked(std::move(line), kLoaderPause, true);
    status_.activity = "Typing the Speediboot loader";
    if (log_) log_("Speediboot: sending the loader (" + std::to_string(lines) + " lines)");
    return true;
}

bool AdtEngine::loaderSending() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return loaderActiveLocked();
}

bool AdtEngine::loaderActiveLocked() const
{
    // The pause after the last line counts: ADTPro goes back to full speed
    // only once it has slept it (CommsThread.Worker.run: sleep, then
    // flushReceiveBuffer, then setFullSpeed).
    if (loaderTail_) return true;
    for (const Chunk& c : outbox_)
        if (c.loader) return true;
    return false;
}

std::size_t AdtEngine::pendingAnswers() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    std::size_t n = 0;
    for (const Chunk& c : outbox_)
        if (!c.loader) n += c.bytes.size() - c.pos;
    return n;
}

bool AdtEngine::quiet() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return outbox_.empty() && !waiting_ && jobs_.empty() && writes_.empty();
}

bool AdtEngine::working() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return waiting_ || !jobs_.empty();
}

AdtEngine::Status AdtEngine::status() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return status_;
}

bool AdtEngine::vsDriveReadOnly(std::size_t drive) const
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (drive >= config_.readOnly.size()) return false;
    return vsOpen_ ? vs_.readOnly()[drive] : config_.readOnly[drive];
}

std::string AdtEngine::vsDrivePath(std::size_t drive) const
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (drive >= config_.volumes.size() || config_.volumes[drive].empty()) return {};
    return vsOpen_ ? vs_.servedPath(drive) : closedPaths_[drive];
}

// ── the parser ───────────────────────────────────────────────────────────

void AdtEngine::resetParseLocked()
{
    parse_ = Parse::Idle;
    header_.clear();
    payload_.clear();
    crcBytes_.clear();
    blockBytes_.clear();
    dataBytes_.clear();
}

void AdtEngine::byteLocked(uint8_t b)
{
    switch (parse_) {
    case Parse::Idle:
        if (b == kEnvelope) {
            parse_ = Parse::Header;
            header_.clear();
        } else if (b == kVsDrive && vsOpen_) {
            parse_ = Parse::VsDrive;
            std::vector<uint8_t> replies;
            vs_.feed(&b, 1, replies);
            if (!replies.empty()) { ++status_.requests; sendLocked(std::move(replies)); }
            if (!vs_.midPacket()) parse_ = Parse::Idle;
        }
        // Anything else between envelopes is noise, as ADTPro's command
        // loop treats an unknown byte (`commandLoop` default).
        break;
    case Parse::VsDrive: {
        // VSDrive closed mid-packet: never touch vs_ again (bug hunt 2026-12-17).
        if (!vsOpen_) { resetParseLocked(); break; }
        std::vector<uint8_t> replies;
        vs_.feed(&b, 1, replies);
        if (!replies.empty()) {
            ++status_.requests;
            status_.activity = "Serving VSDrive";
            sendLocked(std::move(replies));
        }
        if (!vs_.midPacket()) parse_ = Parse::Idle;
        break;
    }
    case Parse::Header:
        header_.push_back(b);
        if (header_.size() < 4) break;
        // [D] `pullEnvelopeWide`: the check is the XOR of 'A' and the three.
        // [B] protocolwide.apt:457 "EOR of prior four bytes" @ v_2_1_0; [C]
        // FNREQUEST serproto.asm:188-232.
        if ((kEnvelope ^ header_[0] ^ header_[1] ^ header_[2]) != header_[3]) {
            resetParseLocked();
            break;
        }
        payloadLen_ = static_cast<std::size_t>(header_[0]) | (static_cast<std::size_t>(header_[1]) << 8);
        if (header_[2] == kCmdData) {
            // A data packet: its size counts the DECODED bytes, whole pages.
            dataSize_ = payloadLen_;
            if (dataSize_ == 0 || dataSize_ % 256 != 0) { resetParseLocked(); break; }
            dataBytes_.clear();
            dataBytes_.reserve(dataSize_);
            blockBytes_.clear();
            parse_ = Parse::DataBlock;
            break;
        }
        payload_.clear();
        check_ = 0;
        if (payloadLen_ == 0) { envelopeLocked(); break; }
        parse_ = Parse::Payload;
        break;
    case Parse::Payload:
        if (payload_.size() < payloadLen_) {
            payload_.push_back(b);
            check_ ^= b;
            break;
        }
        // The check byte ([D] `pullPayloadWide`; [B] protocolwide.apt:460-461
        // "EOR of the payload" @ v_2_1_0): a bad one drops the
        // request, as the server does.
        if (b != check_) { resetParseLocked(); break; }
        envelopeLocked();
        break;
    case Parse::DataBlock:
        blockBytes_.push_back(b);
        if (blockBytes_.size() == 2) {
            dataBlock_ = blockBytes_[0] | (static_cast<uint32_t>(blockBytes_[1]) << 8);
            dataPos_ = 0;
            dataPrev_ = 0;
            dataRunPending_ = false;
            parse_ = Parse::DataPages;
        }
        break;
    case Parse::DataPages: {
        // [D] `receivePacketWide`: a non-zero byte adds to the last value; a
        // zero is followed by where the run of the last value ends.
        if (dataRunPending_) {
            dataRunPending_ = false;
            std::size_t end = b ? b : 256;
            if (end <= dataPos_) end = dataPos_ + 1;   // at least one (a malformed run; ADTPro's do-while fills to the page end, CRC rejects either)
            while (dataPos_ < end && dataPos_ < 256) { dataBytes_.push_back(dataPrev_); ++dataPos_; }
        } else if (b != 0) {
            dataPrev_ = static_cast<uint8_t>(dataPrev_ + b);
            dataBytes_.push_back(dataPrev_);
            ++dataPos_;
        } else {
            dataRunPending_ = true;
            break;
        }
        if (dataPos_ >= 256) dataPos_ = 0;
        if (dataBytes_.size() >= dataSize_) {
            crcBytes_.clear();
            parse_ = Parse::DataCrc;
        }
        break;
    }
    case Parse::DataCrc:
        crcBytes_.push_back(b);
        if (crcBytes_.size() == 2) {
            parse_ = Parse::Idle;
            dataPacketLocked();
        }
        break;
    }
}

void AdtEngine::envelopeLocked()
{
    const uint8_t command = header_[2];
    std::vector<uint8_t> payload = std::move(payload_);
    resetParseLocked();
    ++status_.requests;
    commandLocked(command, payload);
}

std::string AdtEngine::nameFromPayloadLocked(const std::vector<uint8_t>& payload,
                                             std::size_t trailing) const
{
    // [D] `queryFileSizeWide`, `sendDiskWide`: the name is the payload up
    // to its zero, high bits off; 0x01 then two bytes is "the entry of the
    // last listing at screen p, line l": files[18*(p-1) + (l-3)]. [C] the
    // client's SCRAPE, prodos/conio.asm:318-330 @ v_2_1_0: $01, page + 1 ("so
    // it's never zero"), CV ("will always be +3"), $00; the 18 a screen is
    // the server's (kDirPageLength).
    if (payload.size() <= trailing) return {};
    if (payload[0] == 0x01 && payload.size() >= 3) {
        const long index = static_cast<long>(kDirPageLength) * (static_cast<long>(payload[1]) - 1) +
                           (static_cast<long>(payload[2]) - 3);
        if (index >= 0 && static_cast<std::size_t>(index) < files_.size()) return files_[index];
        return {};
    }
    std::string name;
    for (std::size_t i = 0; i + trailing < payload.size(); ++i) {
        if (payload[i] == 0) break;
        name.push_back(static_cast<char>(payload[i] & 0x7F));
    }
    const auto first = name.find_first_not_of(' ');
    if (first == std::string::npos) return {};
    name = name.substr(first, name.find_last_not_of(' ') - first + 1);
    return name;
}

void AdtEngine::cancelLocked(const std::string& why)
{
    if (ctx_ != Context::None && log_) log_("Transfer abandoned: " + why);
    ctx_ = Context::None;
    image_.clear();
    image_.shrink_to_fit();
    trackBytes_.clear();
    forgetTrackEndLocked();
    status_.activity = "Waiting for the Apple II";
    status_.done = status_.total = 0;
    status_.unit = Status::Unit::None;
}

void AdtEngine::commandLocked(uint8_t command, const std::vector<uint8_t>& payload)
{
    if (command != kCmdSummary) {
        putDone_ = false;
        forgetTrackEndLocked();
    }
    if (command == kCmdAck) { ackLocked(payload); return; }
    if (command == kCmdHome) {
        // [D] `dispatchCommand` 'X': the client is back at its menu. [B]
        // protocolwide.apt:605-614; [C] HOMEREQUEST serproto.asm:38-50.
        if (ctx_ != Context::None) cancelLocked("the Apple II went back to its menu");
        return;
    }
    // Any other command starts something new: what was in hand is over. A
    // send or a listing left un-ACKed is ordinary (no log line), but its
    // image and its bar go with it: a Get of a 32 MB HDV interrupted by a
    // DIR kept the image in memory and its bar on screen under "Waiting for
    // the Apple II" (bug hunt 2026-12-09).
    if (ctx_ == Context::Put || ctx_ == Context::Nibble) {
        cancelLocked("the Apple II sent a new command");
    } else if (ctx_ != Context::None) {
        ctx_ = Context::None;
        image_.clear();
        image_.shrink_to_fit();
        trackBytes_.clear();
        status_.done = status_.total = 0;
        status_.unit = Status::Unit::None;
    }

    const fs::path root = fsPath(config_.folder);
    const fs::path here = cwd_.empty() ? root : root / fsPath(cwd_);
    const bool haveFolder = !config_.folder.empty();

    switch (command) {
    case kCmdCd: {
        // [D] `changeDirectoryWide` → Gui.setWorkingDirectory: 0 done, 6 not.
        // [B] protocolwide.apt:100-104 @ v_2_1_0 ($00 ok, $06 unable).
        const std::string name = nameFromPayloadLocked(payload, 0);
        status_.activity = "Changing folder";
        const std::string cwd = cwd_;
        post([this, name, root, cwd, haveFolder] {
            uint8_t rc = 6;
            std::string next = cwd;
            if (haveFolder && !name.empty()) {
                std::error_code ec;
                // "/" is the chosen folder; an absolute host path is outside
                // the fence; anything else is relative to where the client is.
                fs::path target;
                if (name == "/") target = root;
                else if (!fsPath(name).is_absolute())
                    target = (cwd.empty() ? root : root / fsPath(cwd)) / fsPath(name);
                if (!target.empty()) {
                    const fs::path canon = fs::weakly_canonical(target, ec);
                    const fs::path canonRoot = fs::weakly_canonical(root, ec);
                    if (!ec && fs::is_directory(canon, ec) && isInside(canonRoot, canon)) {
                        next = utf8(canon.lexically_relative(canonRoot));
                        if (next == ".") next.clear();
                        rc = 0;
                    }
                }
            }
            std::lock_guard<std::mutex> lk(mtx_);
            if (rc == 0) {
                cwd_ = next;
                cachedName_.clear();   // a name is looked up in the new folder
                cachedImage_.clear();
                status_.folder = utf8(cwd_.empty() ? root : root / fsPath(cwd_));
            }
            sendByteLocked(rc);
            status_.activity = "Waiting for the Apple II";
            finishJobLocked();
        });
        return;
    }
    case kCmdDir: {
        // [D] `sendDirectoryWide`: payload = filespec, 0, the screen wanted.
        // [C] DIRREQUEST serproto.asm:57-88 @ v_2_1_0.
        if (payload.empty()) return;
        const uint32_t page = payload.back();
        std::string spec;
        for (std::size_t i = 0; i + 2 < payload.size() && payload[i]; ++i)
            spec.push_back(static_cast<char>(payload[i] & 0x7F));
        status_.activity = "Listing the folder";
        post([this, here, spec, page, haveFolder] {
            std::vector<std::string> names;
            if (haveFolder) {
                std::error_code ec;
                for (fs::directory_iterator it(here, ec), end; !ec && it != end; it.increment(ec))
                    names.push_back(utf8(it->path().filename()));
                std::sort(names.begin(), names.end());
                if (!spec.empty() && spec.find_first_not_of(' ') != std::string::npos) {
                    // [D] Gui.getFiles(filespec): * and ? wildcards, any case.
                    const std::string pat = upper(spec);
                    auto match = [&](const std::string& n) {
                        const std::string s = upper(n);
                        std::size_t p = 0, q = 0, star = std::string::npos, mark = 0;
                        while (q < s.size()) {
                            if (p < pat.size() && (pat[p] == '?' || pat[p] == s[q])) { ++p; ++q; }
                            else if (p < pat.size() && pat[p] == '*') { star = p++; mark = q; }
                            else if (star != std::string::npos) { p = star + 1; q = ++mark; }
                            else return false;
                        }
                        while (p < pat.size() && pat[p] == '*') ++p;
                        return p == pat.size();
                    };
                    names.erase(std::remove_if(names.begin(), names.end(),
                                               [&](const std::string& n) { return !match(n); }),
                                names.end());
                }
            }
            std::lock_guard<std::mutex> lk(mtx_);
            files_ = std::move(names);
            dirPage_ = page;
            // The screen: "DIRECTORY OF: " and the folder, a rule of 40
            // dashes, then up to 18 names, each on its own line (a name of
            // exactly 40 columns wraps by itself), a zero, and whether
            // another screen follows.
            std::string folder = status_.folder;
            for (char& c : folder)
                if (static_cast<unsigned char>(c) >= 0x80) c = '?';
            if (folder.size() <= 66) folder = "DIRECTORY OF: " + folder;
            if (folder.size() > 80) folder = folder.substr(folder.size() - 80);
            else if (folder.size() < 80) folder += '\r';
            if (folder.size() <= 40) folder += '\r';
            std::string text = folder + std::string(40, '-');
            uint8_t more = 0;
            if (files_.empty()) {
                text += "NO FILES";
            } else {
                const std::size_t start = static_cast<std::size_t>(page) * kDirPageLength;
                std::size_t end = start + kDirPageLength;
                more = 1;
                if (end >= files_.size()) { more = 0; end = files_.size(); }
                for (std::size_t i = start; i < end; ++i) {
                    std::string name = files_[i];
                    for (char& c : name)
                        if (static_cast<unsigned char>(c) >= 0x80) c = '?';
                    if (name.size() > 40) name = name.substr(0, 38) + "..";
                    text += name;
                    if (name.size() < 40) text += '\r';
                }
            }
            dirPacket_.assign(1024, 0);
            const std::size_t n = std::min<std::size_t>(text.size(), 1022);
            std::memcpy(dirPacket_.data(), text.data(), n);
            dirPacket_[n] = 0;
            dirPacket_[n + 1] = more;
            retries_ = 0;
            ctx_ = Context::DirAck;
            sendDirPacketLocked();
            status_.activity = "Sending the folder listing";
            finishJobLocked();
        });
        return;
    }
    case kCmdSize:
    case kCmdGet: {
        // [D] `queryFileSizeWide` (size, then rc) and `sendDiskWide` (rc,
        // then wait for the client's go).
        const std::string name = nameFromPayloadLocked(payload, command == kCmdGet ? 1 : 0);
        const unsigned bao = command == kCmdGet && !payload.empty() ? std::max<unsigned>(1, payload.back()) : 1;
        status_.activity = command == kCmdGet ? "Opening " + name : "Looking for " + name;
        const bool reuse = command == kCmdGet && name == cachedName_ && !cachedImage_.empty();
        post([this, name, here, haveFolder, command, bao, reuse] {
            LoadedImage img;
            if (reuse) {
                img.rc = 0;
            } else if (haveFolder && safeLeaf(name)) {
                img = loadImage(findInFolder(here, name));
            }
            std::lock_guard<std::mutex> lk(mtx_);
            if (reuse) {
                img.blocks = std::move(cachedImage_);
                cachedName_.clear();
            }
            const uint32_t blocks = static_cast<uint32_t>(img.blocks.size() / kBlock);
            if (command == kCmdSize) {
                // [B] ADTPro 2.1.0 protocolwide.apt, Get: the size reply
                // carries the low block count byte, high byte, then status.
                sendLocked({static_cast<uint8_t>(blocks), static_cast<uint8_t>(blocks >> 8), img.rc});
                cachedName_ = img.rc == 0 ? name : std::string();
                cachedImage_ = img.rc == 0 ? std::move(img.blocks) : std::vector<uint8_t>();
                status_.activity = "Waiting for the Apple II";
            } else if (img.rc == 0) {
                image_ = std::move(img.blocks);
                blocks_ = blocks;
                next_ = 0;
                sending_ = 0;
                fortyCount_ = 0;
                bao_ = bao;
                retries_ = 0;
                ctxName_ = name;
                ctx_ = Context::GetStartAck;
                sendByteLocked(0x00);
                status_.activity = "Sending " + name;
                status_.done = 0;
                status_.total = blocks;
                status_.unit = Status::Unit::Blocks;
            } else {
                sendByteLocked(0x02);
                status_.activity = "Waiting for the Apple II";
                if (log_) log_(dosDeviceName(name)
                                   ? "Get " + name + ": a Windows device name, refused on every host"
                                   : "Get " + name + ": not found or not a disk image");
            }
            finishJobLocked();
        });
        return;
    }
    case kCmdPut:
    case kCmdBatch:
    case kCmdNibble:
    case kCmdMulti: {
        // [D] `receiveDiskWide` / `receiveNibbleDiskWide`: payload = name, 0,
        // blocks (lo, hi). The file's name: ".dsk" for a 140 KB disk, ".po"
        // otherwise, ".nib" for a nibble copy; a batch adds a 4-digit
        // number, the first free one.
        if (payload.size() < 3) return;
        const uint32_t blocks = payload[payload.size() - 2] | (static_cast<uint32_t>(payload.back()) << 8);
        const std::string name = nameFromPayloadLocked(payload, 2);
        const bool nibble = command == kCmdNibble || command == kCmdMulti;
        const bool numbered = command == kCmdBatch || command == kCmdMulti;
        status_.activity = "Preparing to receive " + name;
        post([this, name, here, haveFolder, blocks, nibble, numbered] {
            std::string target;
            bool dos = false;
            std::error_code ec;
            if (haveFolder && safeLeaf(name) && fs::is_directory(here, ec) && (nibble || blocks > 0)) {
                const std::string up = upper(name);
                std::string ext;
                if (nibble) ext = endsWith(up, ".NIB") ? "" : ".nib";
                else if (std::size_t(blocks) * kBlock == kDisk140) {
                    dos = true;
                    ext = (endsWith(up, ".DSK") || endsWith(up, ".DO")) ? "" : ".dsk";
                } else {
                    ext = (endsWith(up, ".PO") || endsWith(up, ".HDV")) ? "" : ".po";
                }
                if (numbered) {
                    const std::string e = nibble ? ".nib" : (dos ? ".dsk" : ".po");
                    for (unsigned n = 1; n <= 9999; ++n) {
                        char num[16];
                        std::snprintf(num, sizeof num, "%04u", n);
                        const fs::path p = here / fsPath(name + num + e);
                        if (fs::symlink_status(p, ec).type() == fs::file_type::not_found) {
                            target = utf8(p);
                            break;
                        }
                    }
                } else {
                    target = utf8(here / fsPath(name + ext));
                }
            }
            // Refused NOW, as ADTPro's server does — [D] `receiveDiskWide` /
            // `receiveNibbleDiskWide` @ 3580637b open the output file before
            // they answer, and say 0x02 when that throws. POM2 answered
            // "ready" on the name alone and found out after the last block:
            // a 20-minute copy ACKed packet by packet, then dropped with one
            // log line while the client showed success. And a file whose
            // host read-only bit is set — POM2's write-protect notch,
            // MediaNotch.h — was replaced by a writable one (bug hunt
            // 2026-12-08).
            std::string refusal;
            if (target.empty()) {
                refusal = dosDeviceName(name) ? "a Windows device name, refused on every host"
                                              : "no folder to write it in, or a bad name";
            } else if (std::error_code dirEc; fs::is_directory(fsPath(target), dirEc)) {
                // A folder of that name: the probe beside it would pass, the
                // copy be ACKed block by block, and the final rename fail
                // after the last block (bug hunt 2026-12-22). ADTPro's server
                // opens the output file first and says 0x02 when that throws.
                refusal = "a folder of that name is in the disk folder";
                target.clear();
            } else if (fs::exists(fsPath(target), ec) && mediaFileIsReadOnly(target)) {
                refusal = "the file of that name is write-protected";
                target.clear();
            } else if (inUseHere(target, config_.volumes)) {
                // One image, one writer: the disk would replace a file this
                // server serves as a VSDrive volume (which then diverted to
                // a `.guest-…` copy and blamed "another program"), one
                // another ADTPro server of this POM2 serves, or one a drive
                // of the emulator holds.
                refusal = "a file of that name is a VSDrive volume being served, or is in a drive of "
                          "POM2: it is not replaced (send the disk under another name)";
                target.clear();
            } else {
                const fs::path probe = tempSiblingPath(fsPath(target));
                std::FILE* f = fopenUtf8(utf8(probe), "wb");
                if (f) std::fclose(f);
                fs::remove(probe, ec);
                if (!f) {
                    refusal = "the folder cannot be written to";
                    target.clear();
                }
            }
            std::lock_guard<std::mutex> lk(mtx_);
            if (target.empty()) {
                sendByteLocked(0x02);   // "unable to write" — the client aborts
                status_.activity = "Waiting for the Apple II";
                if (log_) log_("Receive " + name + ": " + refusal);
            } else {
                target_ = target;
                dosOrder_ = dos;
                numbered_ = numbered;
                badTracks_ = 0;
                blocks_ = nibble ? 0 : blocks;
                next_ = 0;
                retries_ = 0;
                image_.clear();
                image_.reserve(nibble ? kTracks * adt::kNibbleTrackBytes : std::size_t(blocks) * kBlock);
                ctxName_ = utf8(fsPath(target).filename());
                if (nibble) {
                    track_ = 0;
                    trackRetry_ = false;
                    trackBytes_.clear();
                    bestTrack_.clear();
                    bestAccuracy_ = -1.0;
                    ctx_ = Context::Nibble;
                    status_.total = kTracks;
                    status_.unit = Status::Unit::Tracks;
                } else {
                    ctx_ = Context::Put;
                    status_.total = blocks;
                    status_.unit = Status::Unit::Blocks;
                }
                status_.done = 0;
                status_.activity = "Receiving " + ctxName_;
                sendByteLocked(0x00);
            }
            finishJobLocked();
        });
        return;
    }
    case kCmdFile: {
        // [D] `sendBootstrapFileWide`: Speediboot asks for a file by digit;
        // it goes as a letter, its length (lo, hi), then its bytes
        // (CommsThread.Worker.run, binary processing). [C] grub2main.asm
        // :69-160, 240-243 @ v_2_1_0: $B2 / $B6 inside an envelope `$C1 $01
        // $00 $C6 $06`, the payload, the payload again; the reply 'P' / 'A',
        // size lo, hi (hi non-zero), the bytes. protocolwide.apt:338-423
        // ([B], the author's page) still shows the requests as single bytes:
        // stale — Grub2 sends the envelope, and this is the envelope's
        // command. Keep it.
        if (payload.empty()) return;
        const auto& files = config_.bootstrap;
        const std::vector<uint8_t>* bytes = nullptr;
        uint8_t tag = 0;
        const char* what = "";
        switch (payload[0]) {
        case 0xB2: if (files) bytes = &files->prodos;  tag = 'P'; what = "ProDOS"; break;
        case 0xB6: if (files) bytes = &files->client;  tag = 'A'; what = "the ADTPro client"; break;
        case 0xB7: if (files) bytes = &files->vsdrive; tag = 'V'; what = "the VSDrive driver"; break;
        case 0xB8: if (files) bytes = &files->basic;   tag = 'B'; what = "BASIC"; break;
        default: break;
        }
        if (!bytes || bytes->empty()) {
            if (log_) log_("Speediboot asked for a file this server does not have");
            return;
        }
        std::vector<uint8_t> out{tag, static_cast<uint8_t>(bytes->size()),
                                 static_cast<uint8_t>(bytes->size() >> 8)};
        out.insert(out.end(), bytes->begin(), bytes->end());
        sendLocked(std::move(out));
        status_.activity = std::string("Speediboot: sending ") + what;
        if (log_) log_(std::string("Speediboot: sending ") + what);
        return;
    }
    default:
        // The summary 'Y' after a transfer, and anything unknown: its
        // payload is already read ([D] `dispatchCommand` default).
        return;
    }
}

void AdtEngine::sendDirPacketLocked()
{
    sendLocked(dataPacket(dirPacket_.data(), dirPacket_.size(), dirPage_));
}

void AdtEngine::sendGetPacketLocked()
{
    const uint32_t remaining = blocks_ - next_;
    uint32_t count = std::min<uint32_t>(bao_, remaining);
    if (fortyCount_ + count > kClientBufferBlocks) count = kClientBufferBlocks - fortyCount_;
    count = std::max<uint32_t>(count, 1);
    sending_ = count;
    sendLocked(dataPacket(image_.data() + std::size_t(next_) * kBlock, std::size_t(count) * kBlock, next_));
}

void AdtEngine::ackLocked(const std::vector<uint8_t>& payload)
{
    // [B] protocolwide.apt:136-148 @ v_2_1_0: $06 ACK / $15 NAK + the block
    // number. [C] That number is the block the client WANTS, on a NAK too: it
    // moves only after a good packet, and what comes is stored unchecked
    // (serproto.asm:363-410, 485-493 and ethproto.asm:521-562 @ 3580637b). So
    // the block after the packet means "it arrived", even on a NAK: the ACK
    // was lost and the client timed out. [D] `sendPacketWide`
    // (CommsThread.java:2241-2254) sends the old packet again there, which the
    // client writes over the next blocks; a deliberate difference. Any other
    // number: again, 3 times at most ([D], the server's alone). CAN stops.
    const uint8_t type = payload.empty() ? kCan : payload[0];
    const uint32_t block = payload.size() >= 3 ? (payload[1] | (static_cast<uint32_t>(payload[2]) << 8)) : 0;
    switch (ctx_) {
    case Context::GetStartAck:
        // A NAK for block 0 is the first ACK, lost, asked for again.
        if (type != kAck && !(type == kNak && block == 0 && payload.size() >= 3)) {
            cancelLocked("the Apple II declined the disk");
            return;
        }
        ctx_ = Context::GetAck;
        sendGetPacketLocked();
        return;
    case Context::GetAck:
        if ((type == kAck || type == kNak) && block == next_ + sending_) {
            next_ += sending_;
            fortyCount_ += sending_;
            if (fortyCount_ >= kClientBufferBlocks) fortyCount_ = 0;
            retries_ = 0;
            status_.done = next_;
            if (next_ >= blocks_) {
                ++status_.transfers;
                status_.lastCopied = "Sent " + ctxName_ + " (" + std::to_string(blocks_) + " blocks)";
                if (log_) log_(status_.lastCopied);
                ctx_ = Context::None;
                image_.clear();
                // Nothing in hand any more, as after a receive: a window
                // must not show the finished disk's bar under "Waiting".
                status_.activity = "Waiting for the Apple II";
                status_.done = status_.total = 0;
                status_.unit = Status::Unit::None;
                return;
            }
            sendGetPacketLocked();
            return;
        }
        if (type == kCan || ++retries_ > kMaxRetries) { cancelLocked("too many errors sending " + ctxName_); return; }
        sendGetPacketLocked();
        return;
    case Context::DirAck:
        if (type == kAck && block == dirPage_ + 2) {
            ctx_ = Context::None;
            status_.activity = "Waiting for the Apple II";
            return;
        }
        if (type == kCan || ++retries_ > kMaxRetries) { ctx_ = Context::None; return; }
        sendDirPacketLocked();
        return;
    case Context::None: {
        // [D] `dispatchCommand` 'K': a stray acknowledgement, answered with
        // Home. (ADTPro's server sends 19 as the check byte; the XOR of the
        // four bytes is $19, which is what is sent here.) [C] the client
        // sends $19 too: serproto.asm:47 @ v_2_1_0 (`lda #$19 ; Pre-calculted
        // check byte`), $C1 ^ $D8 with the high-bit letters of applechr.i:22.
        // protocolwide.apt:613 ([B]) prints "($18)": wrong — keep $19.
        sendLocked({kEnvelope, 0, 0, kCmdHome, static_cast<uint8_t>(kEnvelope ^ kCmdHome)});
        return;
    }
    default:
        return;
    }
}

// What a Put, a Batch or a Nibble brought, under `target`. A batch's number was
// free when it was asked for and may not be now (two servers share the folder
// by default): the next free one is taken rather than the other's disk.
bool AdtEngine::saveReceived(std::string& target, const std::vector<uint8_t>& disk, bool numbered,
                             std::error_code& ec)
{
    if (!numbered) return writeFileAtomic(fsPath(target), disk.data(), disk.size(), ec, true);
    const fs::path first = fsPath(target);
    const std::string stem = utf8(first.stem()), ext = utf8(first.extension());
    if (stem.size() < 4) return false;
    const std::string base = stem.substr(0, stem.size() - 4);
    for (int n = std::atoi(stem.c_str() + stem.size() - 4); n <= 9999; ++n) {
        char num[16];
        std::snprintf(num, sizeof num, "%04d", n);
        const fs::path p = first.parent_path() / fsPath(base + num + ext);
        if (writeFileAtomic(p, disk.data(), disk.size(), ec, /*replaceExisting=*/false)) {
            target = utf8(p);
            return true;
        }
        if (ec != std::errc::file_exists) return false;
    }
    return false;
}

// ── nibble: the last packet of a track, sent again ──────────────────────
//
// The client goes on only once it has read an ACK for its packet, then the
// track's own answer: ACK, or ENQ for "read it again" ([C] nibble.asm:101-168
// @ ADTPro 3580637b). If that first ACK does not reach it, it sends the packet
// again — over serial with an empty envelope if it read another byte
// (refuseDataLocked), over Ethernet whole, after a timeout, three times at most
// (ethproto.asm:575-600) — while this server already expects the next track.
// [D] ADTPro's own server ACKs any packet with another number than the one it
// expects, and counts this one's bytes into the next track
// (CommsThread.receivePacketWide, receiveNibbleTrackWide). POM2 answered NAK
// until 2026-12-24.

void AdtEngine::trackEndedLocked(std::vector<uint8_t> replyToRepeat)
{
    lastBlock_ = dataBlock_;
    lastBytes_ = std::move(dataBytes_);
    lastReply_ = std::move(replyToRepeat);
}

void AdtEngine::forgetTrackEndLocked()
{
    lastBytes_ = {};
    lastReply_.clear();
}

/// The packet just read (its CRC is good) is that one again: same number,
/// same bytes — the bytes, not the CRC alone, which another packet shares
/// once in 65 536. Only before anything of the next track is in.
/// [F] Sent 26 blocks at once, two successive tracks read as the same 13 312
/// bytes would pass for a repeat: nothing in the packet tells them apart.
/// A formatted track carries its number in its address fields. Settled by: a
/// client that numbers its tracks, which ADTPro's does not.
bool AdtEngine::repeatsTrackEndLocked() const
{
    return !lastReply_.empty() && trackBytes_.empty() && dataBlock_ == lastBlock_ &&
           dataBytes_ == lastBytes_;
}

void AdtEngine::dataPacketLocked()
{
    const uint16_t got = static_cast<uint16_t>(crcBytes_[0] | (crcBytes_[1] << 8));
    const bool good = got == crc16(dataBytes_.data(), dataBytes_.size());
    dataRefused_ = false;
    const uint32_t blocks = static_cast<uint32_t>(dataBytes_.size() / kBlock);
    if (ctx_ == Context::Put) {
        // [D] `receivePacketWide`: the next packet is stored and ACKed; one
        // already stored is ACKed again (the client missed the ACK); a bad
        // one is refused (refuseDataLocked). [B] protocolwide.apt:154-197 @
        // v_2_1_0 (ACK/NAK; :190-191, a duplicate is acknowledged "so the
        // client sends the next one"); [C] PUTACKBLK serproto.asm:265-291.
        // The 3 is the server's alone (D).
        // Whole blocks only: the envelope accepts any whole number of PAGES,
        // and an odd page count stored here would shift every later block by
        // 256 bytes and lengthen the file — refused (bug hunt 2026-12-17).
        if (good && dataBlock_ == next_ && blocks > 0 && blocks <= blocks_ - next_ &&
            dataBytes_.size() % kBlock == 0) {
            image_.insert(image_.end(), dataBytes_.begin(), dataBytes_.end());
            next_ += blocks;
            retries_ = 0;
            status_.done = next_;
            sendByteLocked(kAck);
            if (next_ >= blocks_) {
                // Every block is in: write the file, over one of the same
                // name as ADTPro's server does ("always overwrite",
                // protocolwide.apt; a write-protected one was refused at
                // the request) — the user named it at the Apple, in the
                // folder chosen for the exchange. The client's summary
                // ('Y') follows and is read as any command.
                std::vector<uint8_t> disk = std::move(image_);
                std::string target = target_;
                const bool dos = dosOrder_, numbered = numbered_;
                putDone_ = true;
                ctx_ = Context::None;
                status_.activity = "Saving " + ctxName_;
                post([this, disk = std::move(disk), target, dos, numbered]() mutable {
                    if (dos) disk = prodosToDosOrder(disk);
                    std::error_code ec;
                    const bool ok = saveReceived(target, disk, numbered, ec);
                    const std::string shown = utf8(fsPath(target).filename());
                    const std::string lost = ok ? std::string{} : keepUnsaved(target, disk, ec);
                    std::lock_guard<std::mutex> lk(mtx_);
                    if (ok) { ++status_.transfers; status_.lastCopied = "Received " + shown; }
                    if (log_) log_(ok ? "Received " + shown : lost);
                    status_.activity = "Waiting for the Apple II";
                    status_.done = status_.total = 0;
                    status_.unit = Status::Unit::None;
                    finishJobLocked();
                });
            }
        } else if (good && dataBlock_ < next_) {
            sendByteLocked(kAck);
        } else {
            refuseDataLocked();
        }
        return;
    }
    if (ctx_ == Context::Nibble) {
        // [D] `receiveNibbleTrackWide`: a track's packets number their
        // blocks from 0; 13 312 bytes make the track.
        if (good && repeatsTrackEndLocked()) {
            sendLocked(lastReply_);
            return;
        }
        const uint32_t expected = static_cast<uint32_t>(trackBytes_.size() / kBlock);
        if (good && dataBlock_ == expected && trackBytes_.size() + dataBytes_.size() <= adt::kNibbleCaptureBytes) {
            trackBytes_.insert(trackBytes_.end(), dataBytes_.begin(), dataBytes_.end());
            retries_ = 0;
            sendByteLocked(kAck);
        } else if (good && dataBlock_ < expected) {
            sendByteLocked(kAck);
            return;
        } else {
            refuseDataLocked();
            return;
        }
        if (trackBytes_.size() < adt::kNibbleCaptureBytes) return;
        // [D] `receiveNibbleDiskWide`: analyse; under 0.9, ask for the track
        // again (ENQ) and keep the better of the two reads. Not of an
        // Ethernet client (Config::datagrams): it went on to the next track,
        // which was taken for the second read, and the whole copy was lost.
        const adt::NibbleTrack t = adt::analyzeNibbleCapture(trackBytes_);
        trackBytes_.clear();
        if (t.accuracy > bestAccuracy_) {
            bestAccuracy_ = t.accuracy;
            bestTrack_ = t.track;
            bestFound_ = t.foundLength != 0;
        }
        if (!config_.datagrams && !trackRetry_ && t.accuracy < 0.9) {
            trackRetry_ = true;
            sendByteLocked(kEnq);
            // The client still waits for the ENQ, which it took for a refusal
            // of its packet: both again. A track in ONE packet (26 blocks at
            // once) is not remembered: the same bytes are then the second
            // read, whichever way they came.
            if (dataBlock_ == 0) forgetTrackEndLocked();
            else trackEndedLocked({kAck, kEnq});
            return;
        }
        sendByteLocked(kAck);
        // The ACK alone: a client that asks again after this answer has read,
        // or will read, one of the two bytes; a third would be taken for the
        // ACK of its next packet.
        trackEndedLocked({kAck});
        image_.insert(image_.end(), bestTrack_.begin(), bestTrack_.end());
        if (!bestFound_) ++badTracks_;     // twice without a repeat: saved empty
        ++track_;
        status_.done = track_;
        trackRetry_ = false;
        bestTrack_.clear();
        bestAccuracy_ = -1.0;
        if (track_ < kTracks) return;
        std::vector<uint8_t> disk = std::move(image_);
        std::string target = target_;
        const bool numbered = numbered_;
        const std::string copy = badTracks_ ? " (nibble copy, " + std::to_string(badTracks_) +
            (badTracks_ == 1 ? " track" : " tracks") + " unreadable and left empty)" : " (nibble copy)";
        ctx_ = Context::None;
        status_.activity = "Saving " + ctxName_;
        post([this, disk = std::move(disk), target, numbered, copy]() mutable {
            std::error_code ec;
            const bool ok = saveReceived(target, disk, numbered, ec);
            const std::string shown = utf8(fsPath(target).filename());
            const std::string lost = ok ? std::string{} : keepUnsaved(target, disk, ec);
            std::lock_guard<std::mutex> lk(mtx_);
            if (ok) { ++status_.transfers; status_.lastCopied = "Received " + shown + copy; }
            if (log_) log_(ok ? "Received " + shown + copy : lost);
            status_.activity = "Waiting for the Apple II";
            status_.done = status_.total = 0;
            status_.unit = Status::Unit::None;
            finishJobLocked();
        });
        return;
    }
    // A data packet with nothing in hand: the last one of a Put whose ACK was
    // lost, sent again for ever if nobody answers ([D] ADTPro's server does
    // not), or a client out of step, which ADTPro ignores; so does this.
    // The last packet of a nibble copy's last track is answered as well.
    if (good && putDone_ && dataBlock_ < blocks_) sendByteLocked(kAck);
    else if (good && repeatsTrackEndLocked()) sendLocked(lastReply_);
}

} // namespace pom2
