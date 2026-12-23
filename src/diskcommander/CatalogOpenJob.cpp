// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "CatalogOpenJob.h"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <system_error>
#include <utility>

#ifndef __EMSCRIPTEN__
#include "ThreadGuard.h"
#include <thread>
#endif

namespace pom2 {

struct CatalogOpenJob::Job {
    std::string path;
    Result result;
    std::atomic<bool> done{false}, cancelled{false};
#ifndef __EMSCRIPTEN__
    std::thread worker;
    ~Job() {
        cancelled = true;
        if (worker.joinable()) worker.join();
    }
#endif
};

CatalogOpenJob::CatalogOpenJob() = default;
CatalogOpenJob::~CatalogOpenJob() = default;   // each Job joins its thread

CatalogOpenJob::Result CatalogOpenJob::openNow(const std::string& file, const std::atomic<bool>* cancelled)
{
    Result r;
    r.path = file;
    // The stamp first, as the pane took it before (MediaAutosave.h): a file
    // up to the catalog's 64 MiB is hashed, so an edit made by another
    // program between this open and a commit is seen at the commit.
    r.stamp = stampMediaFile(file, false);
    if (r.stamp.known && r.stamp.size <= (std::uintmax_t{64} << 20)) r.stamp = stampMediaFile(file, true);
    r.opened = r.catalog.open(file, r.error, cancelled);
    return r;
}

void CatalogOpenJob::start(const std::string& file)
{
    retire();
    reap();
    auto job = std::make_unique<Job>();
    job->path = file;
#ifndef __EMSCRIPTEN__
    // Through the barrier every thread wears (ThreadGuard.h); `done` is set
    // by a guard, so a body that threw still finishes and is reaped. When
    // the system has no thread to give, std::thread throws: that is this
    // open's error, not one for the frame that called.
    try {
        job->worker = pom2::guardedThread("DiskCommander", [j = job.get()] {
            struct Done {
                Job* job;
                ~Done() { job->done = true; }
            } finished{j};
            try {
                j->result = openNow(j->path, &j->cancelled);
            } catch (const std::exception& e) {
                j->result = {};
                j->result.path = j->path;
                j->result.error = std::string("Cannot open: ") + e.what();
            }
        });
    } catch (const std::system_error& e) {
        job->result.path = file;
        job->result.error = std::string("Cannot open: ") + e.what();
        job->done = true;
    }
#else
    job->result = openNow(job->path);
    job->done = true;
#endif
    current_ = std::move(job);
}

void CatalogOpenJob::retire()
{
    if (!current_) return;
    current_->cancelled = true;
    retired_.push_back(std::move(current_));
}

void CatalogOpenJob::reap()
{
    // A finished job's thread has returned from its body: the join in its
    // destructor does not wait.
    retired_.erase(std::remove_if(retired_.begin(), retired_.end(),
                                  [](const std::unique_ptr<Job>& j) { return j->done.load(); }),
                   retired_.end());
}

void CatalogOpenJob::cancel()
{
    retire();
    reap();
}

const std::string& CatalogOpenJob::path() const
{
    static const std::string none;
    return current_ ? current_->path : none;
}

bool CatalogOpenJob::take(Result& out)
{
    reap();
    if (!current_ || !current_->done.load()) return false;
    out = std::move(current_->result);
    current_.reset();
    return true;
}

} // namespace pom2
