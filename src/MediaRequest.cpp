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

#include "MediaRequest.h"
#include "MediaSource.h"
#include "ThreadGuard.h"

#include <atomic>
#include <exception>
#include <memory>
#include <thread>
#include <utility>

namespace pom2 {

struct MediaRequest::Job {
    std::string source;
    MediaSourceResult result;
    std::atomic<bool> done{false}, abort{false};
#ifndef __EMSCRIPTEN__
    std::thread worker;
    ~Job() {
        abort = true;
        if (worker.joinable()) worker.join();
    }
#endif
};

MediaRequest::MediaRequest() = default;
MediaRequest::~MediaRequest() = default;

bool MediaRequest::start(std::string source, std::filesystem::path cache)
{
    if (busy()) return false;
    auto job = std::make_unique<Job>();
    job->source = std::move(source);
#ifndef __EMSCRIPTEN__
    // Through the barrier every long-lived thread wears (ThreadGuard.h): it
    // logs what escapes. `done` is set by a guard, so take() cannot wait for
    // ever on a body that threw.
    if (!pom2::startGuardedThread(job->worker, "MediaURL", [j = job.get(), cache = std::move(cache)] {
        struct Done {
            Job* job;
            ~Done() { job->done = true; }
        } done{j};
        try {
            j->result = resolveMediaSource(j->source, cache, &j->abort);
        } catch (const std::exception& e) {
            j->result.error = e.what();
        } catch (...) {
            j->result.error = "Unexpected error opening media";
        }
    })) {
        job->result.error = "The system has no thread to open the disk with";
        job->done = true;
    }
#else
    (void)cache;
    job->result.error = "Opening a disk from a URL requires native curl support";
    job->done = true;
#endif
    job_ = std::move(job);
    return true;
}

void MediaRequest::cancel()
{
    if (job_) job_->abort = true;
}

bool MediaRequest::take(std::string& source, MediaSourceResult& result)
{
    if (!job_ || !job_->done.load()) return false;
    source = std::move(job_->source);
    result = std::move(job_->result);
    if (job_->abort.load()) {
        result.ok = false;
        result.error = "Cancelled";
    }
    job_.reset();
    return true;
}

} // namespace pom2
