// POM2 — GPL-3.0-or-later
//
// HostToolFiles — the host files of pom2_dos33, pom2_prodos, pom2_cpm and
// pom2_disk: what goes in, what comes out, and whose turn it is on an image.

#ifndef POM2_HOST_TOOL_FILES_H
#define POM2_HOST_TOOL_FILES_H

#include "AtomicFileReplace.h"
#include "MediaAutosave.h"
#include "ReadWholeFile.h"
#include "Utf8Path.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#ifndef _WIN32
#  include <unistd.h>
#endif

namespace pom2::hosttool {

/// Every byte of a file or a pipe, or false. A folder is refused (some systems
/// open one, and `put` then emptied the file), and so is a read that fails
/// half-way (ReadWholeFile.h): `put` stored the part it got and said 0.
inline bool readInput(const std::string& path, std::vector<std::uint8_t>& out)
{
    std::error_code ec;
    if (std::filesystem::is_directory(fsPath(path), ec)) return false;
    return readWholeFile(fsPath(path), out) == FileRead::Ok;
}

enum class OutputKind { File, Descriptor, Stdout };

/// Whether `path`, or a link on its way, names an open descriptor. status()
/// looks through one: with `/dev/stdout > file` it says "regular file", and a
/// Mac then refused the temporary in /dev/fd (2026-12-23).
inline OutputKind outputKind(std::filesystem::path path)
{
#ifndef _WIN32
    for (int hop = 0; hop < 40; ++hop) {
        const std::string name = utf8(path.lexically_normal());
        if (name == "/dev/stdout" || name == "/dev/fd/1" || name == "/proc/self/fd/1")
            return OutputKind::Stdout;
        if (name.rfind("/dev/", 0) == 0 || name.rfind("/proc/", 0) == 0)
            return OutputKind::Descriptor;
        std::error_code ec;
        const auto next = std::filesystem::read_symlink(path, ec);
        if (ec) break;
        path = next.is_absolute() ? next : path.parent_path() / next;
    }
#else
    (void)path;
#endif
    return OutputKind::File;
}

/// What `get` and `list` extract. A regular file, or a new one, appears whole
/// or not at all: written in place, a full disk left the beginning of the new
/// file where the user's old one had been (2026-12-23). Anything else (a pipe,
/// /dev/stdout) cannot be renamed over and is written directly, and so is the
/// user's own file in a folder that takes no new one.
inline bool writeOutput(const std::string& path, const std::vector<std::uint8_t>& data)
{
    namespace fs = std::filesystem;
    const fs::path target = fsPath(path);
    std::error_code ec;
    const OutputKind kind = outputKind(target);
    if (kind == OutputKind::Stdout)   // the stream itself: opened again, a redirected file starts over
        return std::fwrite(data.data(), 1, data.size(), stdout) == data.size() && std::fflush(stdout) == 0;
    const auto type = fs::status(target, ec).type();
    bool renames = kind == OutputKind::File &&
                   (type == fs::file_type::regular || type == fs::file_type::not_found);
#ifndef _WIN32
    if (renames && type == fs::file_type::regular) {
        const fs::path folder = resolveReplaceTarget(target).parent_path();
        renames = ::access(folder.empty() ? "." : folder.c_str(), W_OK | X_OK) == 0;
    }
#endif
    if (renames) {
        // A new name beside the old one keeps the old one's permissions, and
        // refuses a file the user has made read-only, as an open did.
        if (type == fs::file_type::regular && !std::ofstream(target, std::ios::binary | std::ios::app))
            return false;
        const fs::path tmp = tempSiblingPath(target);
        if (!prepareTempPath(tmp, ec)) return false;
        bool ok = false;
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
            f.close();   // the last bytes go out here, and can fail here
            ok = static_cast<bool>(f);
        }
        if (ok && type == fs::file_type::regular) {
            std::error_code permEc;
            const auto perms = fs::status(target, permEc).permissions();
            if (!permEc) fs::permissions(tmp, perms, permEc);
        }
        if (ok && replaceFileAtomic(tmp, target, ec)) return true;
        std::error_code rm;
        fs::remove(tmp, rm);
        return false;
    }
    std::ofstream f(target, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    f.close();
    return static_cast<bool>(f);
}

/// The turn a command that changes `image` takes among every tool and every
/// POM2 on this computer (MediaCommitLock), held from BEFORE the image is read
/// until the process ends: two `put` started together both read the same disk,
/// both replaced it and both said 0, and one file was gone (2026-12-23). A
/// command that only reads takes none. Best effort, as the lock is: past its
/// wait the tool goes on.
class ImageTurn {
public:
    ImageTurn(const std::string& image, const std::string& command)
    {
        if (command == "put" || command == "rm" || command == "mkdir")
            lock_.emplace(mediaPathKey(image));
    }
private:
    std::optional<MediaCommitLock> lock_;
};

} // namespace pom2::hosttool

#endif // POM2_HOST_TOOL_FILES_H
