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

#ifndef POM2_MEDIA_REQUEST_H
#define POM2_MEDIA_REQUEST_H

#include <filesystem>
#include <memory>
#include <string>

namespace pom2 {
struct MediaSourceResult;

/// One asynchronous resolution at a time. Owned and polled by the UI thread.
/// Destruction cancels pending work and waits for the worker to stop.
class MediaRequest {
public:
    MediaRequest();
    ~MediaRequest();
    bool start(std::string source, std::filesystem::path cache);
    bool busy() const { return job_ != nullptr; }
    void cancel();
    /// Consume a completed result exactly once, including failures.
    bool take(std::string& source, MediaSourceResult& result);

private:
    struct Job;
    std::unique_ptr<Job> job_;
};
} // namespace pom2

#endif
