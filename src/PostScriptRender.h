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

#ifndef POM2_POSTSCRIPT_RENDER_H
#define POM2_POSTSCRIPT_RENDER_H

// PostScript rendering for the LaserWriter head — by DELEGATION, not by
// interpretation.
//
// PostScript is a Turing-complete language with a full graphics model and
// encrypted, hinted Type 1 fonts: an almost-right interpreter would give a
// subtly wrong page, which is worse than no page. So `ChildProcess` runs
// Ghostscript, as it runs the FujiNet helper, and a raster comes back.
//
// LICENSING. Ghostscript is AGPL and POM2 is GPLv3. Running a SEPARATE PROCESS
// is not linking: it is an optional runtime dependency, not a derived work.
// POM2 ships nothing of it, detects it at runtime, and without it keeps the
// job spooled. Do not turn this into a library binding without revisiting that.
//
// The interchange is PGM (`-sDEVICE=pgmraw`), not PNG: POM2 only writes PNG
// and would need a decoder to read one back.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace pom2 {

/// One rendered sheet. `gray` is one byte per pixel, 0 = full ink and 255 =
/// bare paper (Ghostscript's `pgmraw` convention), row-major, `w` bytes per
/// row.
struct PsRenderPage {
    int                  w = 0;
    int                  h = 0;
    std::vector<uint8_t> gray;
};

/// Where the rendered job came from and what shape it is. The FIRST page is
/// inlined (`w`/`h`/`gray`) because most jobs have exactly one; `more` holds
/// pages 2..n in order.
struct PsRenderResult {
    bool                 ok = false;
    std::string          error;
    int                  w = 0;
    int                  h = 0;
    std::vector<uint8_t> gray;
    /// Pages past the first. Ghostscript writes every `showpage` into the
    /// same `pgmraw` file when the output name carries no `%d`, so they arrive
    /// as consecutive `P5` blocks: read them all, or a job is cut in silence.
    std::vector<PsRenderPage> more;
    /// `more.size()`, kept as a plain count for status text.
    int                  extraPages = 0;
    /// The interpreter was stopped because it ran out of time — as opposed
    /// to rejecting the job. The spooler treats the two differently: a job
    /// that never finished takes the jobs waiting behind it with it.
    bool                 timedOut = false;
};

/// A job to render: the bytes the guest sent, and the sheet to put them on.
struct PsRenderRequest {
    std::vector<uint8_t> postscript;
    int    dpi      = 144;      ///< match the ImageWriter page raster
    double widthIn  = 8.5;
    double heightIn = 11.0;
};

/// The interpreter POM2 will use, or "" when there is none. Looks for
/// `gs` (and `gswin64c` on Windows) the same way the FujiNet helper is found.
/// Cheap enough to call per panel frame; it does no process work.
std::string findPostScriptInterpreter();

/// True when `data` looks like a PostScript job rather than a text or Diablo
/// stream. Deliberately narrow: a leading `%!` (the DSC magic every driver
/// emits), optionally after the Ctrl-D and whitespace a previous job left.
/// A false positive here would swallow a plain text job into the interpreter.
bool looksLikePostScript(const uint8_t* data, std::size_t n);

/// A host path made safe to hand to Ghostscript's `-sOutputFile=`.
///
/// `%` is a FORMAT introducer there (`out%d.pgm` numbers the pages), so a
/// scratch directory holding a literal `%` would make gs write elsewhere or
/// refuse. Doubling every `%` is the documented escape; gs collapses `%%`
/// back to one.
std::string escapeGsOutputFile(const std::string& path);

/// Standard PostScript job separator. Drivers send it to mark end-of-job, and
/// it is what tells the spooler a job is complete rather than still arriving.
constexpr uint8_t kPsEndOfJob = 0x04;   // Ctrl-D

/// Run `req` through the interpreter at `interpreterPath` and fill `out`.
///
/// SYNCHRONOUS and BLOCKING: it spawns a process and waits for it. Never call
/// it from the UI thread, and never with `stateMutex` held — a page takes tens
/// to hundreds of milliseconds. `PostScriptSpooler` is the asynchronous wrapper.
///
/// `scratchDir` receives the temporary .ps and .pgm; both are removed before
/// returning, on success and on failure alike.
bool renderPostScript(const std::string& interpreterPath,
                      const std::string& scratchDir,
                      const PsRenderRequest& req,
                      PsRenderResult& out,
                      const std::atomic<bool>* cancel = nullptr,
                      int timeoutMs = 0);

/// The longest one job may hold the interpreter (`timeoutMs` = 0 above).
constexpr int kPsRenderTimeoutMs = 20000;

/// How much interpreter time the spooler may spend — the bound a per-job
/// timeout cannot give.
///
/// The guest writes the program, and `{} loop` is seven bytes: 16 queued jobs,
/// each stopped at the timeout, are ~340 s of a pegged core from ~250 guest
/// bytes. A cap on the queue only bounds a burst, so the time is counted.
///
/// A token bucket of interpreter wall time: `kCapacityMs` to spend at once,
/// earned back at one part in `kRefillDivisor` of real time. EVERY render is
/// charged, not just the ones that time out — a job that loops for 19 s and
/// then says `showpage` burns the same core. A job is given
/// min(timeout, what is left); under `kMinGrantMs` it is not started at all.
///
/// The numbers are policy, not measurement [F]. A real page renders in well
/// under a second and reaches POM2 at the printer port's pace, so honest
/// printing never comes near 60 s in hand or one second in five sustained;
/// a hostile stream gets its first minute and then 20 % of one core.
/// Settled by: a report of a legitimate job this refuses.
struct PsRenderBudget {
    static constexpr int kCapacityMs    = 60000;
    static constexpr int kRefillDivisor = 5;
    static constexpr int kMinGrantMs    = 2000;

    /// Credit `wallMs` of elapsed real time.
    void refill(int64_t wallMs)
    {
        if (wallMs <= 0) return;
        // The remainder is carried: refilling every frame (16 ms) would
        // otherwise earn 3 ms where 3.2 are due, or nothing at all under 5.
        const int64_t earned = wallMs + carryMs_;
        carryMs_   = earned % kRefillDivisor;
        availableMs_ = std::min<int64_t>(capacityMs_,
                                         availableMs_ + earned / kRefillDivisor);
    }
    /// Debit a render that took `renderMs`.
    void charge(int64_t renderMs)
    {
        if (renderMs > 0)
            availableMs_ = std::max<int64_t>(0, availableMs_ - renderMs);
    }
    /// The timeout the next job may have, or 0 when it may not start.
    int grantMs() const
    {
        if (availableMs_ < std::min<int64_t>(kMinGrantMs, capacityMs_)) return 0;
        return static_cast<int>(
            std::min<int64_t>(kPsRenderTimeoutMs, availableMs_));
    }
    /// Milliseconds of real time until `grantMs()` answers again.
    int64_t waitMs() const
    {
        const int64_t need = std::min<int64_t>(kMinGrantMs, capacityMs_);
        return availableMs_ >= need
                   ? 0 : (need - availableMs_) * kRefillDivisor - carryMs_;
    }
    int64_t availableMs() const { return availableMs_; }
    /// Start again with `capacityMs` in hand (tests shrink it; 0 keeps).
    void restart(int64_t capacityMs = 0)
    {
        if (capacityMs > 0) capacityMs_ = capacityMs;
        availableMs_ = capacityMs_;
        carryMs_     = 0;
    }

private:
    int64_t capacityMs_  = kCapacityMs;
    int64_t availableMs_ = kCapacityMs;
    int64_t carryMs_     = 0;
};

/// Parse a binary PGM (`P5`), or several concatenated (a multi-page job): the
/// first block fills `out`'s own fields, the others go to `out.more`. Exposed
/// so it can be tested without an interpreter, which most CI machines lack.
bool parsePgm(const uint8_t* data, std::size_t n, PsRenderResult& out);

/// Asynchronous front end for `renderPostScript`.
///
/// The guest's bytes arrive on the UI thread (the printer pump runs there);
/// the render happens on a guarded worker and the UI collects the page later.
/// Nothing here ever takes `stateMutex`; it is host-side only.
class PostScriptSpooler
{
public:
    PostScriptSpooler() = default;
    ~PostScriptSpooler();

    PostScriptSpooler(const PostScriptSpooler&)            = delete;
    PostScriptSpooler& operator=(const PostScriptSpooler&) = delete;

    /// Where the temporary .ps / .pgm go. Must be set before the first job.
    void setScratchDir(std::string dir);
    /// The sheet a rendered page must fit, in pixels and dots per inch.
    void setPageGeometry(int dpi, double widthIn, double heightIn);

    /// Feed bytes from the guest. A Ctrl-D (`kPsEndOfJob`) ends the job and
    /// starts a render; bytes arriving while one runs are held for the next.
    /// A Ctrl-D arriving DURING a render closes that next job and queues it:
    /// dropping the separator would weld two jobs into one unreadable stream.
    void feed(const uint8_t* data, std::size_t n);

    /// Render what has been fed so far without waiting for a Ctrl-D, for the
    /// driver that just stops sending: a serial line has no end-of-file, so
    /// the UI decides (an idle timer, or the panel's own button).
    void flushNow();

    /// UI thread: collect a finished page, if there is one. Returns false and
    /// leaves `out` alone when nothing is ready.
    bool takeResult(PsRenderResult& out);

    /// A render is in flight. The UI shows this; it is also why `feed` holds
    /// rather than starting a second interpreter.
    bool busy() const;
    /// Bytes waiting for a Ctrl-D or a `flushNow`.
    std::size_t pendingBytes() const;
    /// Complete jobs waiting for the interpreter to free up.
    std::size_t queuedJobs() const;

    /// Drop everything: the buffer, any finished page not yet collected. Does
    /// NOT abandon a running render — that would leak the child process — so
    /// it waits for one to finish and discards the result. The time budget
    /// starts full again.
    void reset();

    /// Jobs dropped unrendered since construction, for either reason: they
    /// waited behind one that ran out of time, or the time budget was spent
    /// (`PsRenderBudget`).
    std::size_t droppedJobs() const;
    /// Replace the time budget's capacity and start it full. For tests — the
    /// real one takes a minute of interpreter time to exhaust.
    void setRenderBudgetMs(int capacityMs);

private:
    /// Move `pending_` into `queued_` as one complete job. Caller holds `mtx_`.
    void closeJobLocked();
    /// Start the job at the head of `queued_` if the interpreter is free AND
    /// the result slot is empty (starting one would overwrite an uncollected
    /// page). Caller must hold `mtx_`; the retired worker handle is moved into
    /// `retired` for the caller to join OUTSIDE the lock (joining under `mtx_`
    /// deadlocks — the worker takes it to publish).
    void startNextLocked(std::thread& retired);
    void joinWorker();
    /// Credit the budget with the real time since the last call. `mtx_` held.
    void refillBudgetLocked();

    mutable std::mutex   mtx_;
    std::string          scratchDir_;
    int                  dpi_      = 144;
    double               widthIn_  = 8.5;
    double               heightIn_ = 11.0;
    std::vector<uint8_t> pending_;      // bytes since the last Ctrl-D
    /// Jobs closed by a Ctrl-D and waiting their turn. One interpreter runs
    /// at a time; a second job must WAIT, not merge into the first.
    std::deque<std::vector<uint8_t>> queued_;
    std::vector<uint8_t> inFlight_;
    PsRenderResult       done_;
    bool                 haveResult_ = false;
    bool                 busy_       = false;
    std::thread          worker_;
    std::atomic<bool>    cancel_{false};   // set by the destructor only

    PsRenderBudget       budget_;
    std::chrono::steady_clock::time_point budgetStamp_ =
        std::chrono::steady_clock::now();
    /// One warning per exhaustion, not one per refused job: the stream that
    /// spends the budget is the one that would also fill the log.
    bool                 budgetWarned_ = false;
    std::size_t          droppedJobs_  = 0;

    /// A runaway job must not eat the heap. A page of PostScript is a few
    /// tens of KB; a megabyte is already a driver gone wrong.
    static constexpr std::size_t kMaxJobBytes = 4u << 20;
    /// …and neither must a queue of them. Past this the OLDEST waiting job is
    /// dropped, and logged: the newest is the one the user is waiting for.
    static constexpr std::size_t kMaxQueuedJobs = 16;
};

} // namespace pom2

#endif // POM2_POSTSCRIPT_RENDER_H
