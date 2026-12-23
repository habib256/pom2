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

// PrinterHistory implementation. See the header for the on-disk layout and
// why the index is a tab-separated text file rather than JSON.

#include "PrinterHistory.h"

#include "AtomicFileReplace.h"
#include "ImageWriter.h"
#include "Logger.h"
#include "ReadWholeFile.h"
#include "ThreadGuard.h"

// Declarations only — the single non-static stb implementations live in
// Pom2HgrPaintHost.cpp, the same arrangement ImageWriterPdf.cpp documents.
#include "stb_image.h"
#include "stb_image_write.h"
#include "Utf8Path.h"
#include "PngFile.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <atomic>
#include <cerrno>
#include <limits>
#include <locale>
#include <optional>
#include <sstream>
#include <thread>

// The store lock's two system calls. `AtomicFileReplace.h` has already pulled
// in <windows.h> (NOMINMAX) or <fcntl.h>/<unistd.h>.
#ifdef _WIN32
#  include <fcntl.h>
#  include <io.h>
#  include <share.h>
#  include <sys/stat.h>
#elif !defined(__EMSCRIPTEN__)
#  include <sys/file.h>
#endif

namespace pom2 {

namespace {

namespace fs = std::filesystem;

constexpr const char* kIndexName = "index.txt";
/// Version tag on the index's first line. An index POM2 does not recognise is
/// ignored rather than half-parsed — a stale format must not produce garbage
/// entries pointing at files that mean something else.
constexpr const char* kIndexMagic = "pom2-printer-history\t1";

// A normal printer page is only a few megapixels. Keep enough headroom for
// long paper while refusing compressed image bombs before stb allocates the
// decoded raster (which is then copied into the caller's RGBA vector).
constexpr uintmax_t kMaxPagePngBytes = 64u * 1024u * 1024u;
// Sized from what the HEAD can put on paper, not from a round number: the
// caps are a decompression-bomb guard and have to sit ABOVE POM2's own
// output. A tractor form runs to kMaxPaperLengthIn, so at the DEFAULT
// 144 dpi any sheet past 56.9" already blew a flat 8192 — addPage archived
// the PNG and committed the index row, and loadRgba then refused to reopen
// the user's own printout, for good.
constexpr int kMaxPageDimension =
    static_cast<int>(ImageWriter::kMaxPaperLengthIn * ImageWriter::kMaxDpi) + 1;
constexpr uint64_t kMaxPagePixels =
    static_cast<uint64_t>(ImageWriter::kMaxPaperWidthIn * ImageWriter::kMaxDpi + 1) *
    static_cast<uint64_t>(ImageWriter::kMaxPaperLengthIn * ImageWriter::kMaxDpi + 1);

bool validPageDimensions(int w, int h)
{
    return w > 0 && h > 0 && w <= kMaxPageDimension && h <= kMaxPageDimension &&
           static_cast<uint64_t>(w) * h <= kMaxPagePixels;
}

bool readPaperMeasure(std::string text, double& value)
{
    // Older builds wrote with the host's locale and may have used a comma.
    std::replace(text.begin(), text.end(), ',', '.');
    std::istringstream input(text);
    input.imbue(std::locale::classic());
    return (input >> value) && input.peek() == std::char_traits<char>::eof();
}

/// Sheets ejected within this many seconds of each other belong to the same
/// print job. A multi-page document ejects its sheets seconds apart; a new
/// document minutes later is a new job.
constexpr int64_t kJobGapSeconds = 90;

int64_t nowEpoch()
{
    return static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
}

std::string nowStamp()
{
    const std::time_t t = static_cast<std::time_t>(nowEpoch());
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    // 72, not 20: `%04d` is a MINIMUM width, and nothing in the type system
    // stops `tm_year + 1900` (an int) from needing 11 characters, so the
    // fields' worst case is 72 bytes. GCC 13 says so out loud under -O3 +
    // _FORTIFY_SOURCE (-Wformat-truncation), and it is right that a 32-byte
    // buffer can only answer by truncating — which would put a malformed
    // timestamp in the durable print-history index rather than fail loudly.
    char buf[80];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

/// Same instant as `nowStamp`, but shaped for a filename (no spaces, no
/// colons — a colon is illegal on Windows and awkward everywhere).
std::string fileStamp()
{
    const std::time_t t = static_cast<std::time_t>(nowEpoch());
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[80];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d-%02d%02d%02d",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

/// Strip anything that would break a tab-separated record. Cheap insurance:
/// the only free-text field is a timestamp POM2 formats itself today, but a
/// label field is the obvious next addition and this is where it would bite.
std::string sanitise(std::string s)
{
    for (char& c : s)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return s;
}

bool validPageFile(const std::string& name)
{
    // `%06llu` is a MINIMUM width, not a cap: after p999999.png the next
    // valid name has seven digits. Accept the full uint64_t decimal width.
    if (name.size() < 11 || name.size() > 25 || name.front() != 'p' ||
        name.compare(name.size() - 4, 4, ".png") != 0)
        return false;
    return std::all_of(name.begin() + 1, name.end() - 4,
                       [](unsigned char c) { return c >= '0' && c <= '9'; });
}

constexpr const char* kLockName = "index.lock";

/// Mutual exclusion between the POM2 processes that share one history
/// directory — it is per user, so two windows print into the same one.
///
/// Every change to the store is a READ-MODIFY-WRITE of the index: merge what
/// is on disk, pick the next `pNNNNNN.png`, write the whole index back. Two
/// instances interleaving those steps both read the same index, both took
/// the same number, and the later index write dropped the earlier one's row
/// — whose PNG the next launch's sweep then deleted, or which was simply
/// overwritten by the other page of the same name (bug hunt 2026-11-18).
/// Unique names alone (`O_EXCL`) would settle the first half and not the
/// second, so the whole transaction is serialised instead.
///
/// An advisory lock on a file of its own, never on the index: the index is
/// replaced by rename on every write, and a lock on the old inode protects
/// nothing. The lock file is never deleted — removing a lock file is itself
/// a race. Held for an index read and write, milliseconds; never across a
/// PNG encode.
///
/// It is BOUNDED. This runs on the render thread, and the other holder may
/// be a process that is stopped in a debugger or hung: after `kWaitMs` the
/// caller goes ahead unlocked, which is exactly the behaviour before this
/// existed, and says so once. On a filesystem that cannot lock at all the
/// same thing happens at once.
///
/// NOT recursive: two of these in one process block each other like two
/// processes do (which is what lets a test stand two instances side by
/// side). No function that holds one may call another that takes one.
class StoreLock
{
public:
    explicit StoreLock(const std::string& dir)
    {
#ifndef __EMSCRIPTEN__      // one tab, one thread: nobody to exclude
        if (dir.empty()) return;
        const fs::path path = pom2::fsPath(dir) / pom2::fsPath(kLockName);
        constexpr int kWaitMs = 2000;
        constexpr int kStepMs = 2;
        for (int waited = 0; ; waited += kStepMs) {
#  ifdef _WIN32
            // A share-nothing open IS the lock: a second open fails with a
            // sharing violation (EACCES) for as long as this one is open,
            // and the system closes it if the process dies.
            int fd = -1;
            if (_wsopen_s(&fd, path.c_str(),
                          _O_RDWR | _O_CREAT | _O_BINARY | _O_NOINHERIT,
                          _SH_DENYRW, _S_IREAD | _S_IWRITE) == 0) {
                fd_ = fd;
                return;
            }
            const bool busy = (errno == EACCES);
#  else
            if (fd_ < 0)
                fd_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
            if (fd_ >= 0 && ::flock(fd_, LOCK_EX | LOCK_NB) == 0) return;
            const bool busy = fd_ >= 0 && (errno == EWOULDBLOCK || errno == EINTR);
#  endif
            if (!busy || waited >= kWaitMs) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(kStepMs));
        }
        release();
        static std::atomic<bool> warned{false};
        if (!warned.exchange(true))
            pom2::log().warn("PrinterHistory",
                "cannot lock " + pom2::utf8(path) + " — continuing without; two "
                "POM2s printing at the same moment may lose a history page");
#else
        (void)dir;
#endif
    }
    ~StoreLock() { release(); }
    StoreLock(const StoreLock&)            = delete;
    StoreLock& operator=(const StoreLock&) = delete;

private:
    void release()
    {
        if (fd_ < 0) return;
#ifdef _WIN32
        _close(fd_);
#elif !defined(__EMSCRIPTEN__)
        ::close(fd_);               // closing the description drops the flock
#endif
        fd_ = -1;
    }
    int fd_ = -1;
};

} // namespace

// ── Open / index ─────────────────────────────────────────────────────────

uint64_t PrinterHistory::highestPageFileNumber() const
{
    // The index is the normal record of which file numbers are taken. When it
    // did not parse there is no record at all — and `nextFile_` then stayed at
    // 1 while `p000001.png…` sat right there on disk. The next print reused
    // p000001, overwrote the oldest printout, and committed a good index
    // naming only that one; the following open() saw a PARSED index and swept
    // every other PNG away. The directory listing is the only surviving
    // evidence of what is taken, so read it.
    uint64_t highest = 0;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(pom2::fsPath(dir_), ec)) {
        const std::string file = pom2::utf8(entry.path().filename());
        std::error_code typeEc;
        if (!entry.is_regular_file(typeEc) || !validPageFile(file)) continue;
        try {
            const uint64_t n = std::stoull(file.substr(1, file.size() - 5));
            if (n > highest) highest = n;
        } catch (...) {
            continue;                       // out of uint64_t range, ignore
        }
    }
    return highest;
}

void PrinterHistory::resumeCountersFromDirectory(bool jobs)
{
    const uint64_t highest = highestPageFileNumber();
    if (highest == std::numeric_limits<uint64_t>::max()) return;
    nextFile_ = std::max(nextFile_, highest + 1);
    if (!jobs) return;
    // Job numbers have no on-disk trace of their own, but they are only ever
    // read back through the index that just failed to parse, so the only
    // requirement is that a new job does not claim a number a surviving page
    // still carries. Walking past the highest file number is enough.
    nextJob_ = std::max(nextJob_, highest + 1);
}

bool PrinterHistory::open(const std::string& dir, std::string& err)
{
    // Retarget the store only once the writer is idle: it caches `dir_` per
    // job, and swapping the directory under a queued page would file it in
    // the wrong place. Also drains, so nothing pending is dropped.
    stopWriter();
    std::string priorErr;
    if (!reconcileWriteFailures(priorErr) && !priorErr.empty())
        pom2::log().warn("PrinterHistory", priorErr);
    retryPendingDeletes();
    pendingDeletes_.clear(); // pending names belong to the previous `dir_`

    std::error_code ec;
    fs::create_directories(pom2::fsPath(dir), ec);
    if (ec) {
        err = "cannot create " + dir + ": " + ec.message();
        return false;
    }
    dir_ = dir;
    pages_.clear();
    nextJob_ = nextFile_ = 1;
    activeJob_ = 0;
    lastPageEpoch_ = 0;
    // The merge tells "a row we dropped" from "a foreign row still being
    // written" by this mark. Left at 0 it took every row open() had just
    // dropped for a foreign one: a PNG deleted by hand came back as a dead
    // row on the first print of every launch (bug hunt 2026-11-18).
    struct MarkMerge {
        PrinterHistory& h;
        ~MarkMerge() { h.nextFileAtLastMerge_ = h.nextFile_; }
    } markMerge{ *this };
    // Read and sweep as one step against another instance's index writes.
    const StoreLock lock(dir_);
    // EVERY row, including those whose PNG is not on disk: another POM2
    // commits its row first and lands the file ~100 ms later, from its writer
    // thread, outside any lock. Read the usual way (missing rows dropped),
    // that page was absent from `live` below, and a PNG that landed between
    // this read and the sweep reaching it was deleted as an orphan — the
    // other window's printout, while it was still showing it (bug hunt
    // 2026-11-18). The dead rows are dropped just below instead.
    const IndexState state = readIndex(/*keepMissing=*/true);
    std::vector<std::string> live;
    live.reserve(pages_.size());
    for (const auto& p : pages_) live.push_back(p.file);
    pages_.erase(std::remove_if(pages_.begin(), pages_.end(),
                                [&](const HistoryPage& p) {
                                    std::error_code pageEc;
                                    return !fs::exists(pom2::fsPath(dir_) / pom2::fsPath(p.file),
                                                       pageEc);
                                }),
                 pages_.end());

    // The sweep below deletes every PNG the index does not mention, and the
    // index is the ONLY record of which those are. An index that did not
    // parse therefore mentions nothing, and the sweep turned "POM2 cannot
    // read this file" into "POM2 deleted up to 200 of your printouts" —
    // silently, on open, for a file that is one truncated write or one
    // foreign version tag away. So: sweep only behind an index we actually
    // read. A bad one is moved aside under a name that says what it is (the
    // user may want to look at it, and a fresh index is written on the next
    // page) and every PNG is left exactly where it is.
    if (state == IndexState::Bad) {
        // Both no-sweep paths leave PNGs on disk that no index accounts for,
        // so the filename counter has to come from the directory instead.
        resumeCountersFromDirectory();
        const fs::path bad = pom2::fsPath(dir_) / pom2::fsPath(kIndexName);
        std::error_code mvEc;
        fs::rename(bad, pom2::fsPath(dir_) /
                            pom2::fsPath(std::string(kIndexName) + ".bad-" + fileStamp()),
                   mvEc);
        pom2::log().warn("PrinterHistory",
            mvEc ? "unreadable index kept in place (" + mvEc.message() +
                       ") — printouts left untouched"
                 : "unreadable index moved aside — printouts left untouched");
        return true;
    }
    if (state == IndexState::Missing) {
        // No index and no way to tell a crash orphan from a printout whose
        // index a user deleted by accident. Keeping the files costs disk;
        // deleting them costs the printouts. The next successful index write
        // makes the sweep possible again.
        resumeCountersFromDirectory();
        return true;
    }

    // Clean safe, unreferenced page files left by a prior locked-file delete
    // or a process killed between PNG creation and index repair.
    for (const auto& entry : fs::directory_iterator(pom2::fsPath(dir_), ec)) {
        const std::string file = pom2::utf8(entry.path().filename());
        std::error_code typeEc;
        if (entry.is_regular_file(typeEc) && validPageFile(file) &&
            std::find(live.begin(), live.end(), file) == live.end())
            removeOrQueue(file);
    }
    return true;
}

PrinterHistory::IndexState PrinterHistory::readIndex(bool keepMissing)
{
    const fs::path path = pom2::fsPath(dir_) / pom2::fsPath(kIndexName);
    std::error_code ec;
    constexpr std::uintmax_t kMaxIndexBytes = 1024u * 1024u;
    const auto bytes = fs::file_size(path, ec);
    std::error_code existsEc;
    const bool present = fs::exists(path, existsEc) && !existsEc;
    if ((!ec && bytes > kMaxIndexBytes) || (ec && present)) {
        pom2::log().warn("PrinterHistory",
                         "refusing oversized or non-regular index");
        return IndexState::Bad;
    }
    // Read whole BEFORE a row is taken: the sweep deletes what the rows do not
    // name, so half an index is Bad, never a short one (ReadWholeFile.h).
    std::string text;
    switch (readWholeFile(path, text, static_cast<std::size_t>(kMaxIndexBytes))) {
        case FileRead::Ok:         break;
        case FileRead::CannotOpen: return present ? IndexState::Bad : IndexState::Missing;
        case FileRead::Failed:
        case FileRead::TooLarge:
            pom2::log().warn("PrinterHistory", "the index could not be read to its end");
            return IndexState::Bad;
    }
    std::istringstream in(text);

    std::string line;
    std::getline(in, line);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line != kIndexMagic) {
        pom2::log().warn("PrinterHistory",
                         "unrecognised index format — starting a fresh history");
        return IndexState::Bad;
    }

    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::istringstream ls(line);
        HistoryPage p;
        std::string job, model, ribbon, pw, pl, w, h, dpi;
        // A truncated final line (killed mid-write) simply fails here and is
        // skipped, which is why the index is append-friendly plain text.
        if (!std::getline(ls, p.file, '\t'))    continue;
        if (!std::getline(ls, p.savedAt, '\t')) continue;
        if (!std::getline(ls, job, '\t'))       continue;
        if (!std::getline(ls, model, '\t'))     continue;
        if (!std::getline(ls, ribbon, '\t'))    continue;
        if (!std::getline(ls, pw, '\t'))        continue;
        if (!std::getline(ls, pl, '\t'))        continue;
        if (!std::getline(ls, w, '\t'))         continue;
        if (!std::getline(ls, h, '\t'))         continue;
        if (!std::getline(ls, dpi))             continue;
        // Never let an edited/corrupt index turn erase/trim into deletion
        // outside the history directory.
        if (!validPageFile(p.file)) continue;

        try {
            p.job    = std::stoull(job);
            p.model  = std::stoi(model);
            p.ribbon = std::stoi(ribbon);
            p.w      = std::stoi(w);
            p.h      = std::stoi(h);
            p.dpi    = std::stoi(dpi);
        } catch (...) {
            continue;                    // malformed record, skip it
        }
        if (!readPaperMeasure(pw, p.paperW) || !readPaperMeasure(pl, p.paperL)) continue;

        // Drop entries whose PNG has gone — a user who deleted files by hand
        // should not get a history full of dead rows.
        std::error_code pageEc;
        if (!keepMissing && !fs::exists(pom2::fsPath(dir_) / pom2::fsPath(p.file), pageEc)) continue;

        nextJob_ = std::max(nextJob_, p.job + 1);
        // File names are pNNNNNN.png; recover the counter so a new page never
        // overwrites an old one.
        try {
            const uint64_t fileNo = std::stoull(
                p.file.substr(1, p.file.size() - 5));
            if (fileNo != std::numeric_limits<uint64_t>::max())
                nextFile_ = std::max(nextFile_, fileNo + 1);
        } catch (...) {
            continue;
        }
        // A PNG belongs to one row. Keep its newest metadata before applying
        // the cap so evicting an older duplicate cannot delete a live file.
        const auto previous = std::find_if(pages_.begin(), pages_.end(),
            [&](const HistoryPage& earlier) { return earlier.file == p.file; });
        if (previous != pages_.end()) pages_.erase(previous);
        if (pages_.size() == kMaxPages) pages_.erase(pages_.begin());
        pages_.push_back(std::move(p));
    }

    // Stored oldest-first; presented newest-first.
    std::reverse(pages_.begin(), pages_.end());
    return IndexState::Parsed;
}

void PrinterHistory::mergeForeignPages()
{
    // The history directory is per user, so two POM2 windows share it. Each
    // used to write ITS pages_ as the whole index — dropping the other's rows
    // — and both picked the same next pNNNNNN.png. The next launch's sweep
    // then deleted every PNG the surviving index did not name.
    std::vector<HistoryPage> own = std::move(pages_);
    pages_.clear();
    const IndexState state = readIndex(/*keepMissing=*/true);
    std::vector<HistoryPage> disk = std::move(pages_);
    pages_ = std::move(own);
    // Jobs only when the index did not parse: a parsed one already carried
    // every job number (readIndex). Walking nextJob_ past the highest PNG on
    // every page split a document in two whenever the writer thread had
    // already landed the previous sheet's file (printer_history, macOS CI
    // 2026-11-23).
    resumeCountersFromDirectory(/*jobs=*/state != IndexState::Parsed);
    if (state != IndexState::Parsed) return;
    auto number = [](const HistoryPage& p) -> uint64_t {
        try { return std::stoull(p.file.substr(1, p.file.size() - 5)); }
        catch (...) { return 0; }
    };
    // A row WE hold that the index no longer names, and whose PNG is gone,
    // was erased or evicted by the other instance (it deletes under the store
    // lock, so by now the file is gone too). Keeping it wrote the row back on
    // our next index write: a dead entry in both windows that only a restart
    // cleared. A page of ours still waiting for its encode has no file yet
    // either, and is not that case.
    {
        std::vector<std::string> waiting;
        {
            std::lock_guard<std::mutex> lk(qMtx_);
            for (const auto& q : queue_) waiting.push_back(q.file);
        }
        auto has = [](const std::vector<std::string>& v, const std::string& f) {
            return std::find(v.begin(), v.end(), f) != v.end();
        };
        pages_.erase(std::remove_if(pages_.begin(), pages_.end(),
            [&](const HistoryPage& p) {
                if (has(waiting, p.file)) return false;
                if (std::any_of(disk.begin(), disk.end(),
                        [&](const HistoryPage& d) { return d.file == p.file; }))
                    return false;
                std::error_code ec;
                return !fs::exists(pom2::fsPath(dir_) / pom2::fsPath(p.file), ec);
            }), pages_.end());
    }
    bool added = false;
    for (auto& d : disk) {
        const bool known = std::any_of(pages_.begin(), pages_.end(),
            [&](const HistoryPage& p) { return p.file == d.file; });
        if (known) continue;
        // A row we no longer hold because WE deleted it has no file left.
        // (A foreign row still being written does — or will, and is kept.)
        if (number(d) < nextFileAtLastMerge_) {
            std::error_code ec;
            if (!fs::exists(pom2::fsPath(dir_) / pom2::fsPath(d.file), ec)) continue;
        }
        pages_.push_back(std::move(d));
        added = true;
    }
    nextFileAtLastMerge_ = nextFile_;
    if (!added) return;
    std::stable_sort(pages_.begin(), pages_.end(),
        [&](const HistoryPage& a, const HistoryPage& b) {
            return number(a) > number(b);              // newest first
        });
    // No trim here: a row dropped without its file is an orphan PNG until
    // the next launch's sweep. The caller trims (trimToCap) and deletes.
}

void PrinterHistory::trimToCap(std::vector<std::string>& evicted)
{
    while (pages_.size() > kMaxPages) {
        evicted.push_back(pages_.back().file);
        pages_.pop_back();
    }
}

bool PrinterHistory::writeIndex(std::string& err) const
{
    const fs::path final = pom2::fsPath(dir_) / pom2::fsPath(kIndexName);
    // Unique per process + per call: two POM2 instances printing into one
    // per-user history both wrote `index.txt.tmp`. See tempSiblingPath().
    const fs::path tmp   = tempSiblingPath(final);

    // Anything already at the temp path is ours to clear or a plant to
    // refuse — trunc would otherwise write through a symlink. See
    // prepareTempPath().
    std::error_code tmpEc;
    if (!prepareTempPath(tmp, tmpEc)) {
        err = "cannot prepare " + pom2::utf8(tmp) + ": " + tmpEc.message();
        return false;
    }
    // The temp name is unique per call, so every failure path must remove it
    // or the history directory grows one orphan per failed write.
    auto discardTemp = [&tmp] {
        std::error_code rm;
        fs::remove(tmp, rm);
    };
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) { err = "cannot write " + pom2::utf8(tmp); return false; }
        out.imbue(std::locale::classic());
        out << kIndexMagic << "\n";
        // Oldest first on disk: appending is then the natural order, and a
        // reader that stops early still has the oldest records intact.
        for (auto it = pages_.rbegin(); it != pages_.rend(); ++it) {
            out << sanitise(it->file) << '\t' << sanitise(it->savedAt) << '\t'
                << it->job << '\t' << it->model << '\t' << it->ribbon << '\t'
                << it->paperW << '\t' << it->paperL << '\t'
                << it->w << '\t' << it->h << '\t' << it->dpi << '\n';
        }
        out.flush();
        out.close();
        if (!out) {
            err = "write failed: " + pom2::utf8(tmp);
            discardTemp();
            return false;
        }
    }

    // Rename over the old index: a crash mid-write then leaves the previous
    // index intact rather than a half-truncated one.
    std::error_code ec;
    if (!replaceFileAtomic(tmp, final, ec)) {
        err = "cannot replace the index: " + ec.message();
        discardTemp();
        return false;
    }
    return true;
}

// ── Background writer ────────────────────────────────────────────────────

PrinterHistory::~PrinterHistory()
{
    stopWriter();
    std::string err;
    if (!reconcileWriteFailures(err) && !err.empty())
        pom2::log().warn("PrinterHistory", err);
}

void PrinterHistory::encodeInline()
{
    {
        std::lock_guard<std::mutex> lk(qMtx_);
        writerQuit_  = true;
        writerAlive_ = false;      // nothing may wait on a worker that does not exist
    }
    // Behind the barrier, as on the writer thread: a page that threw must not
    // leave writerQuit_ set, nor a queue nobody drains (see AliveGuard).
    pom2::runGuarded("PrinterHistory", [this] { writerLoop(); });
    {
        std::lock_guard<std::mutex> lk(qMtx_);
        writerQuit_ = false;
        for (const auto& q : queue_) failedFiles_.push_back(q.file);
        queue_.clear();
    }
    qDoneCv_.notify_all();
}

void PrinterHistory::startWriter()
{
#ifdef __EMSCRIPTEN__
    // The browser build is compiled WITHOUT pthreads by design, so
    // `pthread_create` answers ENOTSUP and `std::thread`'s constructor
    // THROWS — and the same build has no exception landing pads
    // (`-fignore-exceptions` is emcc's default and nothing turns it off), so
    // the throw reaches `std::terminate` → `abort()`. Printing ONE page tore
    // the whole module down: black page, the shell's error box, the machine
    // and every unflushed disk write gone. A guest `PR#1` with a form feed, or
    // the palette's "Print screen", was enough.
    //
    // So encode inline, exactly as `BlockWriteBackExecutor`'s and
    // `EmulationController`'s browser branches already do for the media
    // write-backs. `addPage` has already pushed, and `writerQuit_` makes
    // `writerLoop`'s wait fall straight through — it then drains what is
    // queued and returns on the first empty queue rather than blocking the
    // tab's one thread for ever. The cost is the ~100-140 ms per Letter page
    // at 144 dpi that the thread existed to hide: a visible hitch, which is
    // the price of a page that lands at all.
    encodeInline();
    return;
#else
    if (writer_.joinable()) {
        bool alive = false;
        {
            std::lock_guard<std::mutex> lk(qMtx_);
            alive = writerAlive_;
        }
        if (alive) return;
        // The previous writer is gone (it threw, and ThreadGuard turned that
        // into a return instead of a std::terminate). Reap it and spawn a
        // fresh one rather than queueing onto a thread that will never run
        // again — that is what used to hang `flushPending` for good.
        writer_.join();
        std::lock_guard<std::mutex> lk(qMtx_);
        writerQuit_ = false;
    }
    {
        std::lock_guard<std::mutex> lk(qMtx_);
        writerAlive_ = true;
    }
    const bool started = pom2::startGuardedThread(writer_, "PrinterHistory", [this] {
        // Clears the liveness flag on EVERY exit, including the one through
        // the exception barrier, and wakes whoever is waiting on the queue.
        struct AliveGuard {
            PrinterHistory* h;
            ~AliveGuard()
            {
                {
                    std::lock_guard<std::mutex> lk(h->qMtx_);
                    h->writerAlive_ = false;
                    // Anything still queued has just lost its only consumer.
                    // A producer that read `writerAlive_ == true` a moment
                    // ago — between the throw and this lock — has already
                    // pushed onto a queue nothing will drain, and no later
                    // liveness check can see that push: the flag it tested
                    // was still true. So the DYING thread disowns the queue
                    // here, under the same lock the push takes. The pages
                    // surface through the normal write-failure path (the row
                    // leaves the index, the user is told) instead of sitting
                    // invisible until the next flush.
                    //
                    // Harmless on the normal exit: writerLoop only returns
                    // with the queue empty.
                    for (const auto& q : h->queue_)
                        h->failedFiles_.push_back(q.file);
                    h->queue_.clear();
                }
                h->qDoneCv_.notify_all();
                h->qCv_.notify_all();
            }
        } guard{this};
        writerLoop();
    });
    // No thread to be had: the page is encoded here, as in the browser.
    if (!started) encodeInline();
#endif
}

void PrinterHistory::stopWriter()
{
    if (!writer_.joinable()) return;
    {
        std::lock_guard<std::mutex> lk(qMtx_);
        writerQuit_ = true;
    }
    // The loop only returns once the queue is EMPTY, so this drains rather
    // than discards: a sheet ejected a frame before the user quit still lands
    // on disk.
    qCv_.notify_all();
    writer_.join();
    std::lock_guard<std::mutex> lk(qMtx_);
    writerQuit_ = false;
}

void PrinterHistory::writerLoop()
{
    for (;;) {
        PendingWrite job;
        std::string  dir;
        {
            std::unique_lock<std::mutex> lk(qMtx_);
            qCv_.wait(lk, [this] { return writerQuit_ || !queue_.empty(); });
            if (queue_.empty()) return;         // asked to quit, nothing left
            // COPIED, not moved: the entry has to stay visible at the front
            // until its file exists, so loadRgba() can serve a sheet the user
            // clicked on before the encode finished.
            job = queue_.front();
            dir = dir_;
        }

        std::vector<uint8_t> rgba;
        ImageWriter::pageToRgba(job.page, rgba);
        const fs::path out = pom2::fsPath(dir) / pom2::fsPath(job.file);
        std::error_code commitEc;
        const bool written = rgba.size() >= static_cast<size_t>(job.page.w) *
                                            static_cast<size_t>(job.page.h) * 4 &&
                             writeRgbaPng(out, rgba.data(), job.page.w, job.page.h, commitEc);
        if (!written) {
            pom2::log().warn("PrinterHistory",
                             "cannot write " + pom2::utf8(out) +
                             (commitEc ? ": " + commitEc.message() : ""));
        }

        {
            std::lock_guard<std::mutex> lk(qMtx_);
            if (!written) failedFiles_.push_back(job.file);
            if (!queue_.empty()) queue_.pop_front();
        }
        qDoneCv_.notify_all();
        qCv_.notify_all();                      // a producer may want the room
    }
}

void PrinterHistory::flushPending()
{
    {
        std::unique_lock<std::mutex> lk(qMtx_);
        // `|| !writerAlive_`: this runs on the ImGui render thread (erase,
        // clear, quit), and waiting on "the queue drains" alone means waiting
        // forever when the thread that drains it has died — the window stops
        // painting, the cancel button included. A dead writer instead fails
        // the accepted pages the way a failed encode does: they leave the
        // queue, land in `failedFiles_`, and reconcileWriteFailures() drops
        // their rows from the durable index so nothing points at a PNG that
        // will never exist.
        qDoneCv_.wait(lk, [this] { return queue_.empty() || !writerAlive_; });
        if (!queue_.empty()) {
            pom2::log().warn("PrinterHistory",
                "the page writer is gone — discarding " +
                std::to_string(queue_.size()) + " unwritten page(s)");
            for (const auto& q : queue_) failedFiles_.push_back(q.file);
            queue_.clear();
        }
    }
    retryPendingDeletes();
    std::string err;
    if (!reconcileWriteFailures(err) && !err.empty())
        pom2::log().warn("PrinterHistory", err);
}

size_t PrinterHistory::pendingWrites() const
{
    std::lock_guard<std::mutex> lk(qMtx_);
    return queue_.size();
}

// ── Storing ──────────────────────────────────────────────────────────────

bool PrinterHistory::queuePage(ImageWriter::Page page, int model, int ribbon,
                               double paperW, double paperL)
{
    bool kept = true;
    if (queued_.size() >= kMaxQueued) { queued_.pop_front(); kept = false; }
    queued_.push_back({std::move(page), model, ribbon, paperW, paperL});
    return kept;
}

bool PrinterHistory::addQueued(std::string& err)
{
    while (!queued_.empty()) {
        const Queued& q = queued_.front();
        if (!addPage(q.page, q.model, q.ribbon, q.paperW, q.paperL, err)) return false;
        queued_.pop_front();
    }
    return true;
}

bool PrinterHistory::addPage(const ImageWriter::Page& page, int model,
                             int ribbon, double paperW, double paperL,
                             std::string& err)
{
    if (dir_.empty()) { err = "history is not open"; return false; }
    if (!validPageDimensions(page.w, page.h) ||
        page.pix.size() != static_cast<size_t>(page.w) * page.h) {
        err = "invalid page raster dimensions";
        return false;
    }

    const auto previousPages = pages_;
    // Merge → pick the number → write the index is ONE step against any
    // other POM2 on this directory (StoreLock). Released before the sheet is
    // queued: that push may wait on the encoder, and the lock is not to be
    // held across an encode.
    std::optional<StoreLock> lock;
    lock.emplace(dir_);
    mergeForeignPages();

    char name[32];
    std::snprintf(name, sizeof(name), "p%06llu.png",
                  static_cast<unsigned long long>(nextFile_));

    const int64_t now = nowEpoch();
    const uint64_t previousNextJob = nextJob_;
    const uint64_t previousActiveJob = activeJob_;
    const uint64_t previousNextFile = nextFile_;
    const int64_t previousLastPage = lastPageEpoch_;
    HistoryPage p;
    p.file    = name;
    p.savedAt = nowStamp();
    // Sheets ejected close together are one document; a sheet much later is
    // a new one. Without this every page of a report is its own "job" and
    // re-preview becomes useless.
    // The global next number may have advanced when another window printed.
    if (lastPageEpoch_ == 0 || now - lastPageEpoch_ > kJobGapSeconds)
        activeJob_ = nextJob_++;
    p.job = activeJob_;
    p.model  = model;
    p.ribbon = ribbon;
    p.paperW = paperW;
    p.paperL = paperL;
    p.w      = page.w;
    p.h      = page.h;
    p.dpi    = page.dpi;

    // Treat metadata as a transaction. In particular, do not queue the PNG
    // until the index commit succeeds: a locked index on Windows used to make
    // addPage return false while the writer still created an unindexed orphan.
    lastPageEpoch_ = now;
    ++nextFile_;
    pages_.insert(pages_.begin(), std::move(p));   // newest first

    std::vector<std::string> evicted;
    trimToCap(evicted);

    if (!writeIndex(err)) {
        pages_ = previousPages;
        nextJob_ = previousNextJob;
        activeJob_ = previousActiveJob;
        nextFile_ = previousNextFile;
        lastPageEpoch_ = previousLastPage;
        return false;
    }

    // The committed index no longer references evicted pages. Deletion is
    // best effort: a transient Windows file lock may leave an orphan, but can
    // no longer leave a live row pointing at a missing file. Under the store
    // lock, so another instance that finds the row gone finds the file gone.
    for (const auto& file : evicted) removeOrQueue(file);
    lock.reset();

    // Hand the sheet to the writer thread rather than encoding it here: this
    // runs on the ImGui render thread, once per ejected sheet, and a Letter
    // page at 144 dpi costs ~100-140 ms to convert and deflate.
    //
    // PUSH FIRST, spawn after, and decide from the liveness read taken in the
    // SAME critical section as the push. Calling startWriter() before the
    // push tested a `writerAlive_` that could go false in between — the page
    // then landed on a queue whose writer was already gone. Reading it under
    // the push's own lock closes that order; a writer dying with the lock not
    // yet taken is handled on its side, by AliveGuard.
    bool needWriter = false;
    {
        std::unique_lock<std::mutex> lk(qMtx_);
        // Same liveness escape as flushPending: a full queue behind a dead
        // writer must not block the render thread. The push still happens —
        // the respawn below gives the page a writer again; the predicate only
        // stops the wait from being unbounded.
        qCv_.wait(lk, [this] {
            return queue_.size() < kMaxPending || !writerAlive_;
        });
        queue_.push_back(PendingWrite{name, page});
        needWriter = !writerAlive_;
    }
    if (needWriter) startWriter();
    qCv_.notify_all();
    return true;
}

bool PrinterHistory::reconcileWriteFailures(std::string& err)
{
    std::vector<std::string> failed;
    {
        std::lock_guard<std::mutex> lk(qMtx_);
        failed.swap(failedFiles_);
    }
    if (failed.empty()) return true;

    // An index write like any other: merged first and under the store lock,
    // or it publishes OUR list as the whole index and another instance's
    // rows are gone from it.
    const StoreLock lock(dir_);
    if (!dir_.empty()) mergeForeignPages();
    pages_.erase(std::remove_if(pages_.begin(), pages_.end(),
                                [&](const HistoryPage& p) {
                                    return std::find(failed.begin(), failed.end(),
                                                     p.file) != failed.end();
                                }),
                 pages_.end());

    std::vector<std::string> evicted;
    trimToCap(evicted);
    std::string indexErr;
    const bool indexOk = dir_.empty() || writeIndex(indexErr);
    if (indexOk && !dir_.empty())
        for (const auto& file : evicted) removeOrQueue(file);
    err = "discarded " + std::to_string(failed.size()) +
          " print-history page(s) whose PNG could not be written";
    if (!indexOk) err += "; " + indexErr;
    return false;
}

bool PrinterHistory::pollWriteFailures(std::string& err)
{
    retryPendingDeletes();
    return reconcileWriteFailures(err);
}

void PrinterHistory::removeOrQueue(const std::string& file)
{
    if (!validPageFile(file)) return;
    bool stillQueued = false;
    {
        std::lock_guard<std::mutex> lk(qMtx_);
        stillQueued = std::any_of(queue_.begin(), queue_.end(),
                                  [&](const PendingWrite& q) {
                                      return q.file == file;
                                  });
    }
    std::error_code ec;
    const bool removed = fs::remove(pom2::fsPath(dir_) / pom2::fsPath(file), ec);
    if ((ec || stillQueued) &&
        std::find(pendingDeletes_.begin(), pendingDeletes_.end(), file) ==
            pendingDeletes_.end()) {
        pendingDeletes_.push_back(file);
        if (ec)
            pom2::log().warn("PrinterHistory",
                             "could not delete " + file + ": " + ec.message());
    } else if (removed) {
        pendingDeletes_.erase(std::remove(pendingDeletes_.begin(),
                                          pendingDeletes_.end(), file),
                              pendingDeletes_.end());
    }
}

void PrinterHistory::retryPendingDeletes()
{
    const auto pending = pendingDeletes_;
    for (const auto& file : pending) removeOrQueue(file);
}

// ── Reading back ─────────────────────────────────────────────────────────

bool PrinterHistory::loadRgba(const HistoryPage& p, std::vector<uint8_t>& rgba,
                              int& w, int& h, std::string& err) const
{
    if (!validPageFile(p.file)) {
        err = "invalid history page filename";
        return false;
    }
    // A sheet the writer has not reached yet is served straight from the
    // queue. The panel puts a freshly archived page on screen within a frame,
    // which is well inside the ~100 ms its encode takes.
    {
        std::lock_guard<std::mutex> lk(qMtx_);
        for (const auto& q : queue_) {
            if (q.file != p.file) continue;
            ImageWriter::pageToRgba(q.page, rgba);
            w = q.page.w;
            h = q.page.h;
            return true;
        }
    }

    const fs::path full = pom2::fsPath(dir_) / pom2::fsPath(p.file);
    std::error_code ec;
    const uintmax_t fileBytes = fs::file_size(full, ec);
    if (ec || fileBytes > kMaxPagePngBytes) {
        err = ec ? "cannot stat " + pom2::utf8(full)
                 : "history page exceeds the encoded-size limit";
        return false;
    }
    int infoW = 0, infoH = 0, infoComp = 0;
    if (!stbi_info(pom2::utf8(full).c_str(), &infoW, &infoH, &infoComp) ||
        !validPageDimensions(infoW, infoH)) {
        err = "history page dimensions are invalid or too large";
        return false;
    }
    int comp = 0;
    unsigned char* data = stbi_load(pom2::utf8(full).c_str(), &w, &h, &comp, 4);
    if (!data) {
        err = "cannot read " + pom2::utf8(full);
        return false;
    }
    if (!validPageDimensions(w, h)) {
        stbi_image_free(data);
        err = "decoded history page dimensions are too large";
        return false;
    }
    rgba.assign(data, data + static_cast<size_t>(w) * h * 4);
    stbi_image_free(data);
    return true;
}

std::vector<const HistoryPage*> PrinterHistory::jobPages(uint64_t job) const
{
    std::vector<const HistoryPage*> out;
    for (const auto& p : pages_)
        if (p.job == job) out.push_back(&p);
    // `pages_` is newest first; a job reads oldest first.
    std::reverse(out.begin(), out.end());
    return out;
}

// ── Deleting ─────────────────────────────────────────────────────────────

bool PrinterHistory::erase(const HistoryPage& p, std::string& err)
{
    // The selection may refer into pages_. Reconciling a failed write
    // during the flush can move or erase that row.
    const std::string file = p.file;
    if (!validPageFile(file)) {
        err = "invalid history page filename";
        return false;
    }
    // Never delete a file the writer is still about to create — it would be
    // resurrected moments later as an orphan the index does not mention.
    // A user-paced action can afford the wait; a per-sheet encode could not.
    flushPending();
    const auto previousPages = pages_;
    const StoreLock lock(dir_);              // after flushPending: not recursive
    mergeForeignPages();                     // see addPage()
    pages_.erase(std::remove_if(pages_.begin(), pages_.end(),
                                [&](const HistoryPage& q) { return q.file == file; }),
                 pages_.end());
    std::vector<std::string> evicted;
    trimToCap(evicted);
    if (!writeIndex(err)) {
        pages_ = previousPages;
        return false;
    }
    removeOrQueue(file);
    for (const auto& gone : evicted) removeOrQueue(gone);
    return true;
}

bool PrinterHistory::clear(std::string& err)
{
    flushPending();                          // see erase()
    const auto previousPages = pages_;
    const StoreLock lock(dir_);              // after flushPending: not recursive
    // "Everything" includes what another instance printed since we last
    // looked: unmerged, its rows left the index here and its PNGs stayed on
    // disk as orphans until the next launch.
    mergeForeignPages();
    const auto doomed = pages_;
    pages_.clear();
    if (!writeIndex(err)) {
        pages_ = previousPages;
        return false;
    }
    for (const auto& p : doomed) removeOrQueue(p.file);
    lastPageEpoch_ = 0;
    activeJob_ = 0;
    return true;
}

} // namespace pom2
