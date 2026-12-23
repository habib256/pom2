// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
//
// A catalog opened off the UI thread. Reading a 32 MiB hard-disk image,
// hashing it for the external-change check (`MediaFileStamp`) and decoding
// a ShrinkIt archive that expands to 64 MiB held the Disk Commander's window
// for as long as that took (bug hunt 2026-12-22). The job does that work on
// a thread of its own, into a DiskCatalog nobody else sees, and the pane
// takes the finished catalog on the UI thread (`take`), where it swaps it
// for its live one. Nothing here touches ImGui, a pane or a host callback.
//
// One job at a time per pane: `start` or `cancel` sets the running one
// aside — its result is never taken — and a job set aside is joined once
// it has finished (`take` reaps it) or when the job object is destroyed.
// So closing the window or opening something else returns at once; only
// destroying the Commander itself may wait, for a decode already running.
// No stateMutex anywhere: the file is a host file, read with no lock held.
//
// Under Emscripten there is no thread (the browser build is single-
// threaded): `start` does the work before it returns.

#include "DiskCatalog.h"
#include "MediaAutosave.h"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace pom2 {

class CatalogOpenJob {
public:
    struct Result {
        std::string path;
        DiskCatalog catalog;
        MediaFileStamp stamp;   // the file as it was read (time, size, hash)
        std::string error;      // empty when the catalog opened
        bool opened = false;
    };

    CatalogOpenJob();
    ~CatalogOpenJob();
    CatalogOpenJob(const CatalogOpenJob&) = delete;
    CatalogOpenJob& operator=(const CatalogOpenJob&) = delete;

    /// Opens `file` in the background; a job already running is cancelled.
    void start(const std::string& file);
    /// The running job's result will never be taken.
    void cancel();
    /// A job is running or finished and not yet taken.
    bool busy() const { return current_ != nullptr; }
    /// The path being opened ("" when idle).
    const std::string& path() const;
    /// The finished job's result, once; false while it runs or when idle.
    /// Also joins the jobs set aside that have finished.
    bool take(Result& out);

    /// The work itself, on any thread: what `start` runs.
    static Result openNow(const std::string& file, const std::atomic<bool>* cancelled = nullptr);

private:
    struct Job;
    void retire();
    void reap();
    std::unique_ptr<Job> current_;
    std::vector<std::unique_ptr<Job>> retired_;
};

} // namespace pom2
