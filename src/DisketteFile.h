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

#pragma once

#include "AtomicFileReplace.h"
#include "Utf8Path.h"

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace pom2 {

// Write the final image through the descriptor that claimed the name.
// Retry only collisions reported by the exclusive create itself.
inline bool writeNewDisketteFile(const std::string& path, const std::vector<std::uint8_t>& bytes,
                                 bool& exists, std::string& error)
{
    error.clear();
    exists = false;
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path p(pom2::fsPath(path));
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
        if (ec) {
            error = "cannot create " + pom2::utf8(p.parent_path()) + ": " + ec.message();
            return false;
        }
    }
    // Never over an existing file, and the test that says so must BE the
    // create. The first version checked `exists` and then committed through
    // writeFileAtomic, whose rename replaces whatever is at the target — so
    // two POM2 instances picking the same stamped name in the same second,
    // or a file copied into place between the check and the rename, lost the
    // file that got there first (bug hunt 2026-09-16). O_EXCL is the atomic
    // form of "only if it does not exist".
#ifdef _WIN32
    const int fd = ::_wopen(p.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
                            _S_IREAD | _S_IWRITE);
#else
    const int fd = ::open(p.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
#endif
    if (fd < 0) {
        const int e = errno;
        exists = e == EEXIST;
        error = exists ? path + " already exists — pick another name"
                              : "cannot create " + path + ": " + std::strerror(e);
        return false;
    }
    std::size_t done = 0;
    bool ok = true;
    while (done < bytes.size()) {
#ifdef _WIN32
        const int n = ::_write(fd, bytes.data() + done,
                               static_cast<unsigned int>(bytes.size() - done));
#else
        const ssize_t n = ::write(fd, bytes.data() + done, bytes.size() - done);
#endif
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { ok = false; break; }
        done += static_cast<std::size_t>(n);
    }
    const int writeErr = ok ? 0 : errno;
#ifdef _WIN32
    if (::_close(fd) != 0) ok = false;
#else
    if (::close(fd) != 0) ok = false;
#endif
    if (ok) ok = pom2::syncFileContents(p, ec);
    if (!ok) {
        // Ours to remove: nobody else could have had it.
        std::error_code rm;
        fs::remove(p, rm);
        error = "cannot write " + path + ": " +
                (writeErr ? std::strerror(writeErr)
                          : (ec ? ec.message() : std::string("short write")));
        return false;
    }
    pom2::syncParentDirectory(p);
    return true;
}

} // namespace pom2
