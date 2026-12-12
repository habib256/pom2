#include "FujiNetRuntime.h"

#include "AtomicFileReplace.h"
#include "ResourcePaths.h"
#include "Utf8Path.h"

#include <filesystem>
#include <system_error>

namespace pom2 {
namespace fs = std::filesystem;

namespace {

const char* platformTag()
{
#if defined(__APPLE__) && defined(__aarch64__)
    return "macos-arm64";
#elif defined(__APPLE__) && defined(__x86_64__)
    return "macos-x64";
#elif defined(_WIN32) && defined(_M_X64)
    return "windows-x64";
#elif defined(__linux__) && defined(__x86_64__)
    return "linux-x64";
#else
    return "";
#endif
}

const char* exeName()
{
#ifdef _WIN32
    return "fujinet.exe";
#else
    return "fujinet";
#endif
}

bool complete(const fs::path& root)
{
    std::error_code ec;
    return fs::is_regular_file(root / pom2::fsPath(exeName()), ec) &&
           fs::is_regular_file(root / "fnconfig.ini", ec) &&
           fs::is_regular_file(root / "data" / "autorun.po", ec);
}

// The v1.3.2 Linux packages installed the program without its x bit, and a
// copy made from one keeps that: put back on the user's own copy, new or old.
std::string ready(const fs::path& target)
{
    const fs::path exe = target / pom2::fsPath(exeName());
    std::error_code ec;
    fs::permissions(exe, fs::perms::owner_exec, fs::perm_options::add, ec);
    return pom2::utf8(exe);
}

} // namespace

std::string bundledFujiNetExecutable()
{
    const char* tag = platformTag();
    if (!*tag) return {};
    const fs::path rel = fs::path("fujinet-pc-APPLE") / pom2::fsPath(tag) / pom2::fsPath(exeName());
    const fs::path dir = executableDir();
    if (dir.empty()) return {};
    // Probe only executable-relative package roots. A writable ROM override
    // directory must not be able to replace a program we execute.
    for (const fs::path& base : {dir, dir / ".." / "share" / "POM2", dir / ".."}) {
        const fs::path exe = base / rel;
        if (complete(exe.parent_path())) return pom2::utf8(fs::absolute(exe));
    }
    return {};
}

bool prepareBundledFujiNet(std::string& executable, std::string& error)
{
    executable.clear();
    error.clear();
    const std::string sourceExe = bundledFujiNetExecutable();
    if (sourceExe.empty()) return false;

    const fs::path source = pom2::fsPath(sourceExe).parent_path();
    const fs::path root = userDataDir() / "fujinet-pc-APPLE" / "v1.5.2";
    const fs::path target = root / pom2::fsPath(platformTag());
    if (complete(target)) {
        executable = ready(target);
        return true;
    }

    // Never copy directly into the live directory. A unique sibling lets a
    // later launch retry after a crash without deleting the old partial
    // staging tree or colliding with another POM2 process.
    std::error_code ec;
    if (fs::exists(target, ec)) {
        error = "Incomplete FujiNet runtime at " + pom2::utf8(target);
        return false;
    }
    fs::create_directories(root, ec);
    if (ec) {
        error = "Cannot create FujiNet data directory: " + ec.message();
        return false;
    }
    fs::path staging;
    do {
        staging = tempSiblingPath(target);
        if (fs::exists(staging, ec)) continue; // possible PID reuse after a crash
        if (ec) {
            error = "Cannot inspect FujiNet staging path: " + ec.message();
            return false;
        }
        break;
    } while (true);
    fs::copy(source, staging, fs::copy_options::recursive, ec);
    if (ec || !complete(staging)) {
        error = "Cannot copy bundled FujiNet runtime: " +
                (ec ? ec.message() : std::string("missing CONFIG files"));
        std::error_code cleanupError;
        fs::remove_all(staging, cleanupError);
        return false;
    }
    fs::rename(staging, target, ec);
    if (ec) {
        std::error_code cleanupError;
        fs::remove_all(staging, cleanupError);
        // Another POM2 may have completed the same first-run install while
        // this copy was in progress. Use its complete runtime in that case.
        if (!complete(target)) {
            error = "Cannot activate bundled FujiNet runtime: " + ec.message();
            return false;
        }
    }
    executable = ready(target);
    return true;
}

} // namespace pom2
